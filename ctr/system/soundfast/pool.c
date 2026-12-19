/* Production G2D queue, substituting a host pthread for the 3DS worker. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "plat_thread.h"

unsigned ctr_worker_tasks, ctr_audio_tasks;
extern unsigned g2d_par_workers(void);

#ifdef CTR_TEST_SYSTEM
#include <sched.h>
#include <time.h>
extern int ctr_audio_shared_ready(void),ctr_audio_collect(void);
extern void ctr_audio_offer(void (*fn)(void));
static unsigned entered,release;
unsigned long long ctr_stamp(void)
{
    struct timespec tv;
    assert(!clock_gettime(CLOCK_MONOTONIC,&tv));
    return tv.tv_sec*1000000000ull+tv.tv_nsec;
}
static void stalled(void)
{
    __atomic_store_n(&entered,1,__ATOMIC_RELEASE);
    while (!__atomic_load_n(&release,__ATOMIC_ACQUIRE)) sched_yield();
}
static void probe(void)
{
    const unsigned long long end=ctr_stamp()+2000000000ull;
    assert(ctr_audio_shared_ready());
    /* An offer can race startup and be cancelled before the worker wakes. */
    while (!__atomic_load_n(&entered,__ATOMIC_ACQUIRE)) {
        assert(ctr_stamp()<end);
        if (ctr_audio_shared_ready()) {
            ctr_audio_offer(stalled);
            for (int i=0;i<100;++i) sched_yield();
            assert(!ctr_audio_collect());
        }
    }
    assert(!ctr_audio_shared_ready());
    __atomic_store_n(&release,1,__ATOMIC_RELEASE);
    while (!ctr_audio_shared_ready()) {
        assert(ctr_stamp()<end);
        sched_yield();
    }
    /* A job already published at the deadline is taken exactly once. */
    do {
        assert(ctr_stamp()<end);
        ctr_audio_offer(stalled);
        for (int i=0;i<100;++i) sched_yield();
        if (ctr_audio_collect()) break;
        while (!ctr_audio_shared_ready()) {
            assert(ctr_stamp()<end);
            sched_yield();
        }
    } while (1);
    assert(ctr_audio_tasks==1);
    ctr_audio_tasks=0;
}
#endif

#ifdef CTR_TEST_CALIBRATION
static unsigned stamps;
unsigned long long ctr_stamp(void)
{
    /* A zero-resolution clock must end calibration in serial mode. */
    ++stamps;
    return 1;
}
#endif

BwThread *ctr_compositor_start(void (*fn)(void *), int *shared)
{
#ifdef CTR_TEST_SYSTEM
    *shared=1;
#else
    *shared=0;
#endif
    return bw_thread_start(fn,NULL);
}

static void check_work(void)
{
    printf("%u audio blocks used the helper.\n",ctr_audio_tasks);
#ifdef CTR_TEST_SYSTEM
    /* The deterministic probe above checked the worker was functional.
     * The real clock can legitimately choose serial for every track. */
#elif defined(CTR_TEST_CALIBRATION)
    assert(stamps==2*2*32 && ctr_audio_tasks<=32);
#else
    assert(ctr_audio_tasks>0);
#endif
}

__attribute__((constructor)) static void start_worker(void)
{
    /* The pool registers its join after this check, so it runs first. */
    assert(!atexit(check_work));
#ifdef CTR_TEST_SYSTEM
    assert(!ctr_audio_shared_ready());
#endif
    assert(g2d_par_workers()==1);
#ifdef CTR_TEST_SYSTEM
    probe();
#endif
}
