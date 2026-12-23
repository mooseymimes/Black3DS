/* Eidos' cooperative OSThread scheduler runs on libctru kernel threads.
 * The run token and all wait predicates remain in sdk/os_thread.c. */
#include "plat_thread.h"

#include <stdlib.h>
#include <time.h>
#include <3ds/thread.h>
#include <3ds/os.h>
#include <3ds/svc.h>
#include <3ds/synchronization.h>

/* Eidos and libctru spell the 32-bit scalar types differently on ARM. */
extern void bw_panic(const char *what, unsigned int addr, const char *detail);

struct BwMutex { LightLock lock; };
struct BwCond { CondVar cond; };
/* A thread from start_thread waits for its next job when one is done.
 * ctr_compositor_start makes its own thread and leaves `keeps` zero. */
struct BwThread {
    Thread thread;
    void (*fn)(void *);
    void *arg;
    LightEvent go, done;
    bool keeps;
};

/* Set up before the first callback or game thread can take this lock. */
static RecursiveLock shared;
static void __attribute__((constructor)) init_shared_lock(void)
{
    RecursiveLock_Init(&shared);
}

void bw_shared_lock(void)   { RecursiveLock_Lock(&shared); }
void bw_shared_unlock(void) { RecursiveLock_Unlock(&shared); }

BwMutex *bw_mutex_create(void)
{
    BwMutex *m = malloc(sizeof(*m));
    if (!m)
        bw_panic("bw_mutex_create", 0, "out of memory");
    LightLock_Init(&m->lock);
    return m;
}

void bw_mutex_destroy(BwMutex *m) { free(m); }
void bw_mutex_lock(BwMutex *m)    { LightLock_Lock(&m->lock); }
void bw_mutex_unlock(BwMutex *m)  { LightLock_Unlock(&m->lock); }

BwCond *bw_cond_create(void)
{
    BwCond *c = malloc(sizeof(*c));
    if (!c)
        bw_panic("bw_cond_create", 0, "out of memory");
    CondVar_Init(&c->cond);
    return c;
}

void bw_cond_destroy(BwCond *c)   { free(c); }
void bw_cond_broadcast(BwCond *c) { CondVar_Broadcast(&c->cond); }
void bw_cond_wait(BwCond *c, BwMutex *m)
{
    CondVar_Wait(&c->cond, &m->lock);
}

/* Gives up pictures and read-ahead copies (system/texcache/pressure.inc). */
extern int ctr_make_room(void) __attribute__((weak));

/* The game starts a new thread for every song. Each one took 512 KiB in one
 * piece, freed it and asked again. Once memory was nearly full that failed,
 * and the game quit to the launcher. Keep one finished thread for the next. */
static BwThread *spare;

static void run_jobs(void *p)
{
    BwThread *t = p;
    for (;;) {
        LightEvent_Wait(&t->go);
        if (!t->fn) return;
        t->fn(t->arg);
        LightEvent_Signal(&t->done);
    }
}

static BwThread *new_thread(s32 prio)
{
    BwThread *t;
    while (!(t = calloc(1, sizeof(*t))) && ctr_make_room && ctr_make_room());
    if (!t)
        bw_panic("bw_thread_start", 0, "out of memory");
    LightEvent_Init(&t->go, RESET_ONESHOT);
    LightEvent_Init(&t->done, RESET_ONESHOT);
    t->keeps = true;
    /* Core 0 works on both 3DS models. Use the same stack budget as the
     * portable Eidos fibers. A host stack also holds C runtime frames.
     * Half of that is still far more than the game's threads use. */
    do {
        t->thread = threadCreate(run_jobs, t, 512u * 1024u, prio, 0, false);
        if (!t->thread)
            t->thread = threadCreate(run_jobs, t, 256u * 1024u, prio, 0, false);
    } while (!t->thread && ctr_make_room && ctr_make_room());
    if (!t->thread)
        bw_panic("bw_thread_start", 0, "libctru threadCreate failed");
    return t;
}

static BwThread *start_thread(void (*fn)(void *), void *arg, bool background)
{
    BwThread *t = __atomic_exchange_n(&spare, NULL, __ATOMIC_ACQ_REL);
    s32 prio;

    if (R_FAILED(svcGetThreadPriority(&prio, CUR_THREAD_HANDLE)))
        prio = 0x30;
    if (prio < 0x18)
        prio = 0x18;
    if (background && prio < 0x3f)
        ++prio;
    if (t)
        svcSetThreadPriority(threadGetHandle(t->thread), prio);
    else
        t = new_thread(prio);
    t->fn = fn;
    t->arg = arg;
    LightEvent_Signal(&t->go);
    return t;
}

BwThread *bw_thread_start(void (*fn)(void *), void *arg)
{
    return start_thread(fn, arg, false);
}

BwThread *bw_thread_start_beside(void (*fn)(void *), void *arg)
{
    return start_thread(fn, arg, true);
}

/* Avoid launching speculative battle-map jobs and parallel compositors
 * when all game threads share one application core. */
int bw_thread_beside(void) { return 0; }
unsigned bw_cpu_count(void) { return 1; }

void bw_thread_join(BwThread *t)
{
    if (t) {
        if (t->keeps) {
            BwThread *none = NULL;
            LightEvent_Wait(&t->done);
            if (__atomic_compare_exchange_n(&spare, &none, t, false,
                                            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
                return;
            t->fn = NULL;
            LightEvent_Signal(&t->go);
        }
        if (R_FAILED(threadJoin(t->thread, U64_MAX)))
            bw_panic("bw_thread_join", 0, "libctru threadJoin failed");
        threadFree(t->thread);
        free(t);
    }
}

unsigned long long bw_thread_self_id(void)
{
    /* Unique for live threads, including the launcher (no Thread handle). */
    return (uintptr_t)getThreadLocalStorage();
}

unsigned long long bw_clock_ns(void)
{
    const u64 ticks = svcGetSystemTick();
    return ticks / SYSCLOCK_ARM11 * 1000000000ull
           + ticks % SYSCLOCK_ARM11 * 1000000000ull / SYSCLOCK_ARM11;
}

int bw_localtime(long long t, struct tm *out)
{
    time_t tt = (time_t)t;
    return localtime_r(&tt, out) ? 0 : -1;
}
