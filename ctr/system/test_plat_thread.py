"""Run sdk/plat_thread.c on the PC with a fake libctru whose memory runs out.

The console quit to the launcher after a lost battle: every song started a
new thread with a 512 KiB stack, and one of those no longer fitted."""
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
HEADER = r"""#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
typedef int32_t s32; typedef uint32_t u32; typedef uint64_t u64; typedef int Result; typedef unsigned Handle;
#define R_FAILED(x) ((x) < 0)
#define R_SUCCEEDED(x) ((x) >= 0)
#define U64_MAX UINT64_MAX
#define CUR_THREAD_HANDLE 0
#define SYSCLOCK_ARM11 268111856ull
typedef struct { pthread_mutex_t m; } LightLock, RecursiveLock;
typedef struct { pthread_cond_t c; } CondVar;
typedef enum { RESET_ONESHOT, RESET_STICKY } ResetType;
typedef struct { pthread_mutex_t m; pthread_cond_t c; int set; } LightEvent;
typedef struct Fake { pthread_t t; void (*fn)(void *); void *arg; int prio; size_t stack; } *Thread;
static inline void LightLock_Init(LightLock *l) { pthread_mutex_init(&l->m, NULL); }
static inline void LightLock_Lock(LightLock *l) { pthread_mutex_lock(&l->m); }
static inline void LightLock_Unlock(LightLock *l) { pthread_mutex_unlock(&l->m); }
static inline void RecursiveLock_Init(RecursiveLock *l) { LightLock_Init(l); }
static inline void RecursiveLock_Lock(RecursiveLock *l) { LightLock_Lock(l); }
static inline void RecursiveLock_Unlock(RecursiveLock *l) { LightLock_Unlock(l); }
static inline void CondVar_Init(CondVar *c) { pthread_cond_init(&c->c, NULL); }
static inline void CondVar_Wait(CondVar *c, LightLock *l) { pthread_cond_wait(&c->c, &l->m); }
static inline void CondVar_Broadcast(CondVar *c) { pthread_cond_broadcast(&c->c); }
static inline void LightEvent_Init(LightEvent *e, ResetType t) { pthread_mutex_init(&e->m, NULL); pthread_cond_init(&e->c, NULL); e->set = 0; }
static inline void LightEvent_Signal(LightEvent *e) { pthread_mutex_lock(&e->m); e->set = 1; pthread_cond_signal(&e->c); pthread_mutex_unlock(&e->m); }
static inline void LightEvent_Wait(LightEvent *e) { pthread_mutex_lock(&e->m); while (!e->set) pthread_cond_wait(&e->c, &e->m); e->set = 0; pthread_mutex_unlock(&e->m); }
Thread threadCreate(void (*fn)(void *), void *arg, size_t stack, int prio, int core, bool detached);
Result threadJoin(Thread t, u64 ns);
void threadFree(Thread t);
Handle threadGetHandle(Thread t);
Result svcGetThreadPriority(s32 *out, Handle h);
Result svcSetThreadPriority(Handle h, s32 prio);
static inline void *getThreadLocalStorage(void) { return (void *)pthread_self(); }
static inline u64 svcGetSystemTick(void) { return 0; }
"""
TEST = r"""#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include "3ds/thread.h"
#include "plat_thread.h"
static size_t room, live;
static unsigned made, freed, asked;
static s32 my_prio = 0x30, last_prio;
static jmp_buf out; static int panicked;
static void *fake_run(void *p) { Thread t = p; t->fn(t->arg); return NULL; }
Thread threadCreate(void (*fn)(void *), void *arg, size_t stack, int prio, int core, bool detached)
{
    if (live + stack > room) return NULL;
    Thread t = calloc(1, sizeof *t);
    t->fn = fn; t->arg = arg; t->prio = prio; t->stack = stack; live += stack; ++made; last_prio = prio;
    assert(!pthread_create(&t->t, NULL, fake_run, t));
    return t;
}
Result threadJoin(Thread t, u64 ns) { return pthread_join(t->t, NULL) ? -1 : 0; }
void threadFree(Thread t) { live -= t->stack; ++freed; free(t); }
Handle threadGetHandle(Thread t) { return 7; }
Result svcGetThreadPriority(s32 *p, Handle h) { *p = my_prio; return 0; }
Result svcSetThreadPriority(Handle h, s32 prio) { assert(h == 7); last_prio = prio; return 0; }
void bw_panic(const char *what, unsigned addr, const char *why) { panicked = 1; longjmp(out, 1); }
static size_t gives;
int ctr_make_room(void) { ++asked; if (!gives) return 0; room += gives; gives = 0; return 1; }
static void add(void *p) { __atomic_add_fetch((int *)p, 1, __ATOMIC_RELAXED); }
static LightEvent hold;
static void wait_then_add(void *p) { LightEvent_Wait(&hold); add(p); }

int main(void)
{
    int n = 0;
    LightEvent_Init(&hold, RESET_ONESHOT);
    /* The first song finds memory. No later one needs any. */
    room = 512 * 1024;
    for (int i = 0; i < 20000; ++i) {
        BwThread *t = bw_thread_start(add, &n);
        if (!i) room = 0;
        bw_thread_join(t);
        assert(n == i + 1);
    }
    assert(made == 1 && !freed && !asked);
    bw_thread_join(NULL);

    /* A kept thread takes the priority of its new job. */
    my_prio = 0x20;
    bw_thread_join(bw_thread_start(add, &n)); assert(last_prio == 0x20);
    bw_thread_join(bw_thread_start_beside(add, &n)); assert(last_prio == 0x21);

    /* Two at once: a second thread, and only one is kept afterwards. */
    room = 1024 * 1024;
    BwThread *a = bw_thread_start(wait_then_add, &n), *b = bw_thread_start(add, &n);
    assert(a != b && made == 2);
    bw_thread_join(b); LightEvent_Signal(&hold); bw_thread_join(a);
    assert(freed == 1 && live == 512 * 1024);

    /* No whole piece: half the stack, before any pictures are given up. */
    room = live + 300 * 1024;
    a = bw_thread_start(wait_then_add, &n); b = bw_thread_start(add, &n);
    assert(made == 3 && !asked && live == 768 * 1024);
    LightEvent_Signal(&hold); bw_thread_join(a); bw_thread_join(b);

    /* Nothing fits: give up pictures and try again. */
    room = live; gives = 512 * 1024;
    a = bw_thread_start(wait_then_add, &n); b = bw_thread_start(add, &n);
    assert(asked == 1 && made == 4);
    LightEvent_Signal(&hold); bw_thread_join(a); bw_thread_join(b);

    /* Still nothing: say so instead of going on without the thread. */
    room = live;
    a = bw_thread_start(wait_then_add, &n);
    if (!setjmp(out)) bw_thread_start(add, &n);
    assert(panicked);
    puts("plat_thread: 20000 songs on one stack; two at once, half stack, make room and panic all right");
    return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / "3ds").mkdir()
        (d / "3ds/thread.h").write_text(HEADER)
        for name in ("os", "svc", "synchronization"):
            (d / f"3ds/{name}.h").write_text('#include "thread.h"\n')
        (d / "plat_thread.h").write_text(
            "#pragma once\ntypedef struct BwMutex BwMutex; typedef struct BwCond BwCond; typedef struct BwThread BwThread;\n"
            "BwThread *bw_thread_start(void (*fn)(void *), void *arg);\n"
            "BwThread *bw_thread_start_beside(void (*fn)(void *), void *arg);\nvoid bw_thread_join(BwThread *t);\n")
        (d / "plat_thread.c").write_text((HERE / "plat_thread.c").read_text(encoding="utf-8"))
        (d / "test.c").write_text(TEST)
        for extra in (["-fsanitize=address,undefined"], ["-fsanitize=thread"]):
            subprocess.run(["gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Werror", *extra, "-pthread", "-I.",
                            "test.c", "plat_thread.c", "-o", "test"], cwd=d, check=True)
            # The panic at the end leaves its thread behind, as the console does.
            subprocess.run(["./test"], cwd=d, check=True, timeout=50, env={"ASAN_OPTIONS": "detect_leaks=0"})


if __name__ == "__main__":
    main()
