/* Eidos' cooperative OSThread scheduler runs on libctru kernel threads.
 * The run token and all wait predicates remain in sdk/os_thread.c. */
#include "plat_thread.h"

#include <stdlib.h>
#include <time.h>
#include <3ds/thread.h>
#include <3ds/os.h>

/* Eidos and libctru spell the 32-bit scalar types differently on ARM. */
extern void bw_panic(const char *what, unsigned int addr, const char *detail);

struct BwMutex { LightLock lock; };
struct BwCond { CondVar cond; };
struct BwThread { Thread thread; };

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

static BwThread *start_thread(void (*fn)(void *), void *arg, bool background)
{
    BwThread *t = malloc(sizeof(*t));
    s32 prio;

    if (!t)
        bw_panic("bw_thread_start", 0, "out of memory");
    if (R_FAILED(svcGetThreadPriority(&prio, CUR_THREAD_HANDLE)))
        prio = 0x30;
    if (prio < 0x18)
        prio = 0x18;
    if (background && prio < 0x3f)
        ++prio;
    /* Core 0 works on both 3DS models. Use the same stack budget as the
     * portable Eidos fibers. A host stack also holds C runtime frames. */
    t->thread = threadCreate(fn, arg, 512u * 1024u, prio, 0, false);
    if (!t->thread)
        bw_panic("bw_thread_start", 0, "libctru threadCreate failed");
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
