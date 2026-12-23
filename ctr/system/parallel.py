"""Use a dedicated New 3DS worker or a smaller share of the Old 3DS system core."""
from pathlib import Path
import sys


def patch(root):
    pool = root / "engine/g2d/par.c"
    source = pool.read_text()
    if "ctr_compositor_start" in source:
        return
    first = source.index("static void start_pool(void)")
    last = source.index("/* Where the pool is started", first)
    assert source[first:last].count("bw_thread_start(worker, NULL)") == 1
    source = source[:first] + r"""
extern BwThread *ctr_compositor_start(void (*fn)(void *), int *shared);

static void stop_pool(void)
{
    if (g_n_workers) {
        bw_mutex_lock(g_m);
        g_stop = 1;
        bw_cond_broadcast(g_work);
        bw_mutex_unlock(g_m);
        bw_thread_join(g_workers[0]);
        g_n_workers = 0;
    }
    bw_cond_destroy(g_work);
    bw_cond_destroy(g_done);
    bw_mutex_destroy(g_m);
}

static void start_pool(void)
{
    g_started = 1;
    if (atexit(stop_pool)) return;
    g_m = bw_mutex_create();
    g_work = bw_cond_create();
    g_done = bw_cond_create();
    g_workers[0] = ctr_compositor_start(worker, &ctr_shared_worker);
    g_n_workers = g_workers[0] != NULL;
}

""" + source[last:]
    # Core 1 can be preempted for long periods. Keep screen-sized tasks on
    # core 0 and let core 1 take only bands, leaving a tail for the caller.
    # The original queue lets the caller drain all work if the helper sleeps.
    def replace(old, new):
        nonlocal source
        if source.count(old) != 1:
            raise ValueError("Unexpected compositor pool near " + old)
        source = source.replace(old, new)

    replace("static int g_started;", """static int g_started;
int ctr_shared_worker;
extern unsigned ctr_audio_tasks;
/* The application thread never waits on the system core for audio.
 * A missed notification is harmless: the mixer cancels unclaimed work.
 * A running job owns only its private snapshot until it releases the slot. */
enum { CTR_IDLE, CTR_OFFERED, CTR_RUNNING };
static unsigned ctr_voice_state;
static void (*ctr_voice_fn)(void);

int ctr_audio_shared_ready(void)
{
    return g_n_workers && ctr_shared_worker &&
        __atomic_load_n(&ctr_voice_state,__ATOMIC_ACQUIRE)==CTR_IDLE;
}

void ctr_audio_offer(void (*fn)(void))
{
    ctr_voice_fn=fn;
    __atomic_store_n(&ctr_voice_state,CTR_OFFERED,__ATOMIC_RELEASE);
    bw_cond_broadcast(g_work);
}

int ctr_audio_collect(void)
{
    unsigned state=CTR_OFFERED;
    if (__atomic_compare_exchange_n(&ctr_voice_state,&state,CTR_IDLE,0,
                                     __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
    if (state!=CTR_IDLE) return 0;
    __atomic_fetch_add(&ctr_audio_tasks,1u,__ATOMIC_RELAXED);
    return 1;
}

typedef struct {
    void (*fn)(void *,unsigned);
    void *job;
} CtrAudioPair;
static void ctr_audio_part(void *ctx,unsigned i)
{
    CtrAudioPair *pair=ctx;
    pair->fn(pair->job,i);
}
extern unsigned ctr_worker_tasks;""")
    replace("while (!g_stop && g_count == 0)",
            """while (!g_stop && g_count <= (ctr_shared_worker ? 2u : 0u) &&
               (!ctr_shared_worker || __atomic_load_n(&ctr_voice_state,__ATOMIC_ACQUIRE)!=CTR_OFFERED))""")
    replace("        pop(&t);\n        bw_mutex_unlock(g_m);\n        run_task(&t);",
            """        if (ctr_shared_worker && g_count<=2u) {
            unsigned state=CTR_OFFERED;
            bw_mutex_unlock(g_m);
            if (__atomic_compare_exchange_n(&ctr_voice_state,&state,CTR_RUNNING,0,
                                             __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
                ctr_voice_fn();
                __atomic_store_n(&ctr_voice_state,CTR_IDLE,__ATOMIC_RELEASE);
            }
            continue;
        }
        if (!pop(&t)) {
            bw_mutex_unlock(g_m);
            continue;
        }
        bw_mutex_unlock(g_m);
        run_task(&t);""")
    replace("        run_task(&t);\n    }\n}", """        run_task(&t);
        unsigned *counter=t.fn==ctr_audio_part ? &ctr_audio_tasks : &ctr_worker_tasks;
        __atomic_fetch_add(counter, 1u, __ATOMIC_RELAXED);
    }
}""")
    replace("if (g_n_workers == 0 || n == 1)",
            "if (g_n_workers == 0 || n == 1 || (ctr_shared_worker && n != 8u))")
    # Only use an existing dedicated worker. Never start the pool from
    # the mixer or wait for a preempted system-core job.
    pool.write_text(source + r"""
int ctr_audio_ready(void)
{
    return g_n_workers && !ctr_shared_worker;
}

int ctr_audio_parallel(void (*fn)(void *,unsigned),void *job)
{
    if (!ctr_audio_ready()) return 0;
    CtrAudioPair pair={fn,job};
    g2d_par_run(2,ctr_audio_part,&pair);
    return 1;
}
""")
    bg = root / "engine/g2d/bg.c"
    src = bg.read_text()
    assert src.count("#define COMPOSE_BANDS 4u") == 1
    assert src.count("    if (height >= COMPOSE_BANDS * 8u)") == 1
    # The first caller can itself be a band job. Select the worker before
    # computing n so the dispatch and the row boundaries agree.
    src = src.replace("    if (height >= COMPOSE_BANDS * 8u)",
                      "    (void)g2d_par_workers();\n    if (height >= COMPOSE_BANDS * 8u)")
    bg.write_text(src.replace("#define COMPOSE_BANDS 4u", """extern int ctr_shared_worker;
#define COMPOSE_BANDS (ctr_shared_worker ? 8u : 4u)"""))
    # Keep the game scheduler, audio and graphics driver on their original
    # threads. This is the only path allowed to request a second core.
    platform = root / "sdk/plat_thread.c"
    with platform.open("a") as out:
        out.write(r"""
#include <unistd.h>
#include <3ds/services/apt.h>
#include "telemetry.h"

BwThread *ctr_compositor_start(void (*fn)(void *), int *shared)
{
    bool newer = false;
    BwThread *t = NULL;
    if (R_SUCCEEDED(APT_CheckNew3DS(&newer)) &&
        access("serial2d", F_OK) != 0) {
        t = calloc(1, sizeof(*t));
        if (t) {
            Result rc = newer ? 0 : APT_SetAppCpuTimeLimit(30);
            t->thread = NULL;
            if (R_SUCCEEDED(rc)) {
                *shared = !newer;
                t->thread = threadCreate(fn, NULL, 192u * 1024u, 0x30, newer ? 2 : 1, false);
                if (!t->thread) *shared = 0;
            }
            if (!newer) ctr_event("system core request", 30, (unsigned)rc);
            if (!t->thread) { free(t); t = NULL; }
        }
    }
    ctr_event("compositor workers", t != NULL, newer);
    return t;
}
""")


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
