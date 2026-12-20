/* gcc -std=c11 -O2 -Wall -Wextra -Werror -pthread ctr/present/tests/report_writer.c -o /tmp/report_writer */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef uint64_t u64;
#define U64_MAX UINT64_MAX
#define SYSCLOCK_ARM11 268111856u
#define CTR_REPORT_WRITER 1
static u64 svcGetSystemTick(void) { static u64 now; return now+=123; }

enum { RESET_ONESHOT=0 };
typedef struct { bool set; } LightEvent;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed=PTHREAD_COND_INITIALIZER;
static pthread_t producer;
static bool stall;
static unsigned blocked;
static int on_main(void) { return pthread_equal(pthread_self(),producer); }
static void lock(void) { assert(!pthread_mutex_lock(&mutex)); }
static void unlock(void) { assert(!pthread_mutex_unlock(&mutex)); }
static void wake(void) { assert(!pthread_cond_broadcast(&changed)); }
static void wait(void) { assert(!pthread_cond_wait(&changed,&mutex)); }

static void LightEvent_Init(LightEvent *e,int mode)
{
    assert(mode==RESET_ONESHOT);
    e->set=false;
}
static void LightEvent_Signal(LightEvent *e)
{
    lock();
    assert(!e->set);
    e->set=true;
    wake();
    unlock();
}
static void LightEvent_Wait(LightEvent *e)
{
    lock();
    /* Force a slow write to remain incomplete until the producer tries
     * to drain it. This makes the backpressure cases independent of sleeps. */
    if (on_main() && stall) {
        assert(!e->set);
        ++blocked;
        stall=false;
        wake();
    }
    while (!e->set) wait();
    e->set=false;
    unlock();
}

typedef struct TestThread {
    pthread_t tid;
    void (*entry)(void *);
    void *arg;
} *Thread;
static struct { bool no_thread,no_exit; unsigned starts,joins,frees; } mock;
static void (*at_shutdown)(void);
static void *worker_entry(void *arg)
{
    Thread t=arg;
    t->entry(t->arg);
    return NULL;
}
static Thread threadCreate(void (*fn)(void *),void *arg,size_t stack,int priority,int core,bool detached)
{
    static struct TestThread t;
    assert(stack==16384 && priority==0x31 && core==0 && !detached && mock.starts==mock.frees);
    if (mock.no_thread) return NULL;
    t.entry=fn;
    t.arg=arg;
    assert(!pthread_create(&t.tid,NULL,worker_entry,&t));
    ++mock.starts;
    return &t;
}
static int threadJoin(Thread t,u64 timeout)
{
    assert(timeout==U64_MAX && mock.joins<mock.starts && on_main());
    assert(!pthread_join(t->tid,NULL));
    ++mock.joins;
    return 0;
}
static void threadFree(Thread t)
{
    assert(t && mock.frees<mock.joins);
    ++mock.frees;
}
static int register_exit(void (*fn)(void))
{
    if (mock.no_exit) return -1;
    at_shutdown=fn;
    return 0;
}

typedef struct { char data[512*1024]; size_t used; unsigned calls; } Capture;
static Capture sd,wire,expected;
static unsigned direct,writes;
static void append(Capture *c,const char *p,size_t size)
{
    assert(size<=sizeof c->data-c->used);
    memcpy(c->data+c->used,p,size);
    c->used+=size;
    ++c->calls;
}
static void stream_line(const char *s)
{
    assert(on_main());
    append(&wire,s,strlen(s));
}
static FILE *main_log;
static size_t sd_write(const void *data,size_t width,size_t n,FILE *file)
{
    assert(file==main_log && width==1 && n);
    lock();
    if (on_main()) {
        assert(!stall);
        ++direct;
    } else {
        while (stall) wait();
        ++writes;
    }
    append(&sd,data,n);
    unlock();
    return n;
}
static int immediate(const char *s,FILE *file)
{
    assert(on_main() && file==main_log);
    lock();
    assert(!stall);
    append(&sd,s,strlen(s));
    unlock();
    return 0;
}

/* Give the worker a different default FILE*. Only the handle captured
 * at report_start may receive a report. */
#undef stderr
#define stderr (on_main() ? main_log : stdout)
#define fwrite sd_write
#define fputs immediate
#define atexit register_exit
#include "../../report_writer.inc"
#include "../../report_batch.inc"
#define CTR_SPRINT_ACTIVE 1
#include "../../report_events.inc"
#undef atexit
#undef fputs
#undef fwrite
#undef stderr

static void line(const char *s)
{
    append(&expected,s,strlen(s));
    ctr_report_line(s);
}
static void batch(const char *s)
{
    ctr_report_begin();
    line(s);
    ctr_report_end();
    assert(!ctr_report.used && !ctr_report.active);
}
static void check(void)
{
    assert(!report_writer.pending);
    assert(sd.used==expected.used && wire.used==expected.used);
    assert(!memcmp(sd.data,expected.data,sd.used));
    assert(!memcmp(wire.data,expected.data,wire.used));
}
static void slow_batch(void)
{
    assert(report_writer.thread && !report_writer.pending);
    lock();
    stall=true;
    unlock();
    size_t previous=sd.used;
    batch("CTR frame 300, delayed write\n");
    /* Overwriting the producer's scratch area must be safe immediately. */
    memset(ctr_report.text,'*',sizeof ctr_report.text);
    lock();
    assert(report_writer.pending && sd.used==previous && wire.used==expected.used);
    unlock();
}
int main(void)
{
    alarm(20); /* Bound a regression that loses either handshake. */
    producer=pthread_self();
    main_log=tmpfile();
    assert(main_log);
    /* Wi-Fi-only launches retain immediate events and periodic batches
     * without touching stderr, even when a sender is connected. */
    assert(!ctr_sd_log);
    line("wireless event\n");
    batch("wireless frame\n");
    assert(sd.used==0 && wire.used==expected.used);
    assert(!memcmp(wire.data,expected.data,wire.used));
    wire.used=expected.used=0;
    ctr_sd_log=1;
    batch("no worker\n");
    mock.no_thread=true;
    report_start();
    batch("failed to create worker\n");
    mock.no_thread=false;
    mock.no_exit=true;
    report_start();
    assert(!report_writer.thread && !at_shutdown);
    batch("failed to register shutdown\n");
    check();
    assert(direct==3 && mock.joins==1 && mock.frees==1);
    mock.no_exit=false;
    report_start();
    assert(report_writer.thread && at_shutdown);
    /* Several overlay events per tick, streamed immediately. Only
     * complete bursts should be visible to the SD worker. */
    unsigned baseline=writes;
    for (unsigned i=0;i<8;++i) {
        const char *s=i%2 ? "CTR event overlay ready 93 4274\n" : "CTR event overlay load 93 4274\n";
        assert(sprint_load_event(i%2 ? "overlay ready" : "overlay load",4274,s));
        append(&expected,s,strlen(s));
        assert(!report_writer.pending && wire.used==expected.used);
    }
    assert(!sprint_load_event("panic",123,"CTR event panic 123 0\n"));
    assert(!sprint_load_event("overlay load",0,"CTR event overlay load 93 0\n"));
    ctr_flush_load_events();
    line("CTR event panic 123 0\n");
    assert(writes==baseline+1);
    check();
    for (unsigned i=0;i<92;++i) {
        const char *s="CTR event overlay ready 94 4274\n";
        assert(sprint_load_event("overlay ready",4274,s));
        append(&expected,s,strlen(s));
    }
    ctr_flush_load_events();
    report_drain();
    check();
    puts("Overlay burst, overflow, immediate network delivery and panic ordering passed.");
    ctr_report_begin();
    ctr_report_end();
    assert(!report_writer.pending);

    slow_batch();
    batch("CTR frame 600, following report\n");
    report_drain();
    check();
    slow_batch();
    line("CTR event panic 24 1\n");
    check();
    slow_batch();
    char huge[4096+17];
    memset(huge,'#',sizeof huge);
    huge[sizeof huge-1]=0;
    ctr_report_begin();
    line(huge+17); /* Exactly 4095 bytes plus terminator. */
    line("split\n");
    line(huge); /* Oversized line bypasses the slot after a drain. */
    line("tail\n");
    ctr_report_end();
    report_drain();
    check();
    assert(blocked==3);

    for (unsigned i=0;i<5000;++i) {
        char msg[64];
        snprintf(msg,sizeof msg,"CTR frame %u, queued write\n",i+1);
        batch(msg);
        if (!(i%37)) line("CTR event overlay ready 21 0\n");
    }
    report_drain();
    check();
    slow_batch();
    at_shutdown();
    report_stop();
    at_shutdown();
    assert(blocked==4 && !report_writer.thread && mock.joins==2 && mock.frees==2);
    check();
    /* The writer also supports an oversized binary request. It is a
     * disk-only interface, so compare its suffix outside the wire trace. */
    report_start();
    slow_batch();
    const size_t offset=expected.used;
    report_write(huge,sizeof huge);
    assert(blocked==5 && direct==4 && sd.used==offset+sizeof huge);
    assert(!memcmp(sd.data,expected.data,offset));
    assert(!memcmp(sd.data+offset,huge,sizeof huge));
    assert(wire.used==offset && !memcmp(wire.data,expected.data,offset));
    report_stop();
    report_stop();
    assert(mock.starts==3 && mock.joins==3 && mock.frees==3 && writes>=5000);
    assert(!fclose(main_log));
    printf("%u worker writes, %zu bytes in order on SD and wire, %u forced waits. "
           "Fallbacks, panic, split, oversize and repeated shutdown passed.\n",writes,offset,blocked);
    return 0;
}
