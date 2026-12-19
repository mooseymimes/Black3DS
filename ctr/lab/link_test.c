/* Linux / WSL: cc -std=c11 -O2 -Wall -Wextra -Werror -pthread link_test.c -o /tmp/link-test && /tmp/link-test
 * Run the real worker + public API in two processes with a datagram pair
 * replacing libctru. Each side has an independent simulated 3DS clock. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define LAB_LINK_TEST 1
#define SYSCLOCK_ARM11 268111856
#define UDS_DATAFRAME_MAXSIZE 0x5c6
#define UDS_DEFAULT_RECVBUFSIZE 0x2e30
#define UDS_HOST_NETWORKNODEID 1
#define UDSCONTYPE_Client 1
#define UDS_SENDFLAG_Default 1
#define R_FAILED(x) ((x)<0)
#define R_SUCCEEDED(x) ((x)>=0)
typedef int32_t Result;
typedef struct { unsigned max_nodes, total_nodes; uint8_t beacon[12]; } udsNetworkStruct;
typedef struct { udsNetworkStruct network; } udsNetworkScanInfo;
typedef struct { unsigned node_bitmask,total_nodes; } udsConnectionStatus;
typedef unsigned udsBindContext;
typedef struct { pthread_t thread; void (*run)(void*); void *arg; } *Thread;
typedef struct {
    atomic_int host,guest,done[2],silent;
    uint8_t beacon[12];
} Network;
static Network *net;
static int side,fd;
static atomic_uint ms;
static unsigned starts,stops,binds,unbinds,packets;
static bool fail_init;

static void *task(void *arg) { Thread t=arg; t->run(t->arg); return NULL; }
static Thread threadCreate(void (*run)(void*),void *arg,unsigned stack,int prio,int core,bool detached)
{
    assert(stack>8192 && prio>=0x18 && !core && !detached);
    Thread t=malloc(sizeof *t);
    t->run=run; t->arg=arg;
    assert(!pthread_create(&t->thread,NULL,task,t));
    return t;
}
static int threadJoin(Thread t,uint64_t timeout)
{
    int rc=timeout ? pthread_join(t->thread,NULL) : pthread_tryjoin_np(t->thread,NULL);
    assert(rc==0 || rc==EBUSY);
    return -rc;
}
static void threadFree(Thread t) { free(t); }
static uint64_t svcGetSystemTick(void) { return (uint64_t)ms*(SYSCLOCK_ARM11/1000); }
static void svcSleepThread(unsigned ns) { ms+=ns/1000000; usleep(ns/64000); }
static int udsInit(unsigned size,const char *name)
{
    assert(size==0x3000 && strlen(name)<=10);
    if (fail_init) return -1;
    assert(starts==stops);
    ++starts;
    return 0;
}
static void udsExit(void) { assert(binds==unbinds); ++stops; }
static void udsGenerateDefaultNetworkStruct(udsNetworkStruct *n,unsigned id,unsigned id8,unsigned max)
{
    assert(id && !id8 && max==2);
    n->max_nodes=max;
}
static int udsCreateNetwork(udsNetworkStruct *n,const char *pass,unsigned len,udsBindContext *ctx,
                            unsigned channel,unsigned recv_size)
{
    assert(!side && n->max_nodes==2 && strlen(pass)+1==len && channel && recv_size>=0x5f4);
    *ctx=++binds;
    return 0;
}
static void udsEjectSpectator(void) { assert(!side); }
static int udsSetApplicationData(const void *p,size_t size)
{
    assert(size==sizeof net->beacon);
    memcpy(net->beacon,p,size);
    net->host=1;
    return 0;
}
static int udsScanBeacons(void *scan,size_t len,udsNetworkScanInfo **list,size_t *count,
                          unsigned id,unsigned id8,void *mac,bool connected)
{
    assert(side && scan && len>=16384 && id && !id8 && !mac && !connected);
    if (!net->host) return 0;
    *list=calloc(2,sizeof **list);
    *count=2;
    for (int i=0; i<2; ++i) {
        udsNetworkStruct *n=&(*list)[i].network;
        n->max_nodes=2; n->total_nodes=2-i;
        memcpy(n->beacon,net->beacon,sizeof net->beacon);
    }
    return 0;
}
static int udsGetNetworkStructApplicationData(const udsNetworkStruct *n,void *buf,size_t len,size_t *out)
{
    assert(n->total_nodes==1 && len==sizeof n->beacon);
    memcpy(buf,n->beacon,len);
    *out=len;
    return 0;
}
static int udsConnectNetwork(const udsNetworkStruct *n,const char *pass,unsigned len,
                             udsBindContext *ctx,unsigned src,unsigned kind,unsigned channel,unsigned size)
{
    assert(side && n->total_nodes==1 && strlen(pass)+1==len && src==1 && kind==1 && channel && size>=0x5f4);
    net->guest=1;
    *ctx=++binds;
    return 0;
}
static void udsSetNewConnectionsBlocked(bool block,bool clients,bool flag)
{
    assert(!side && block && clients && !flag);
}
static int udsGetConnectionStatus(udsConnectionStatus *s)
{
    unsigned h=net->host,g=net->guest;
    if (net->silent) h=g=1; /* signal stalls while service still reports a pair */
    s->total_nodes=h+g; s->node_bitmask=h+g*2;
    return 0;
}
static void udsDestroyNetwork(void) { assert(!side); net->host=0; }
static void udsDisconnectNetwork(void) { assert(side); net->guest=0; }
static void udsUnbind(udsBindContext *ctx) { assert(*ctx==binds); ++unbinds; }
static int udsPullPacket(udsBindContext *ctx,void *data,size_t cap,size_t *len,uint16_t *source)
{
    assert(*ctx==binds);
    ssize_t n=recv(fd,data,cap,MSG_DONTWAIT);
    if (n<0) { assert(errno==EAGAIN); return 0; }
    *source=2-side; *len=n;
    return 0;
}
static Result udsSendTo(unsigned id,unsigned channel,unsigned flags,const void *data,size_t size)
{
    assert(id==2u-side && channel && flags && size<=UDS_DATAFRAME_MAXSIZE);
    if (net->silent || ++packets%7==0) return 0;
    if (packets%11==1) return (Result)0xc86113f0u;
    if (packets%5==0) {
        uint8_t stale[UDS_DATAFRAME_MAXSIZE];
        memcpy(stale,data,size);
        stale[8]^=0xff; /* same wire format, previous session */
        assert(send(fd,stale,size,0)==(ssize_t)size);
        assert(send(fd,stale,3,0)==3);
    }
    assert(send(fd,data,size,0)==(ssize_t)size);
    if (packets%3==0) assert(send(fd,data,size,0)==(ssize_t)size);
    return 0;
}
#include "link.c"

static void wait_state(int state)
{
    int current;
    while ((current=lab_link_poll())!=state) {
        assert(current!=LAB_LINK_ERROR);
        usleep(100);
    }
}
static void stop(void)
{
    lab_link_close();
    assert(lab_link_state()==LAB_LINK_OFF);
    shutdown_radio();
    assert(starts==stops && binds==unbinds);
}
static void failures(void)
{
    side=1;
    fail_init=true;
    lab_link_start(0);
    wait_state(LAB_LINK_ERROR);
    assert(*lab_link_error());
    stop();
    fail_init=false;
    lab_link_start(0);
    while (!ms) usleep(100);
    lab_link_close();
    net->host=1;
    for (int delta=-1;delta<=1;delta+=2) {
        Beacon b={COMM_ID,PROTOCOL+delta,42};
        memcpy(net->beacon,&b,sizeof b);
        lab_link_start(0);
        wait_state(LAB_LINK_ERROR);
        assert(!strcmp(lab_link_error(),version_error));
        stop();
    }
    net->host=0;
}
static void exercise(int leave)
{
#ifdef LAB_TRADE_TEST
    /* Run the normal UDS tests unchanged, then exercise the separate trade
     * rooms using the same lossy datagrams and real worker threads. */
    if (leave==3) {
        extern void trade_radio_test(int);
        trade_radio_test(side);
        assert(radio.room.id==TRADE_COMM_ID && radio.room.version==TRADE_PROTOCOL);
        net->done[side]=1;
        while (!net->done[1-side]) usleep(200);
        stop();
        net->done[side]=2;
        while (net->done[1-side]!=2) usleep(200);
        return;
    }
#endif
    lab_link_start(!side);
    wait_state(LAB_LINK_CONNECTED);
    uint8_t buffer[LAB_LINK_MAX];
    assert(!lab_link_send(buffer,0) && !lab_link_send(buffer,sizeof buffer+1));
    unsigned tx=0,rx=0;
    const unsigned count=80, delay=ms+(side ? 3500 : 0);
    while (tx<count || rx<count || !lab_link_idle()) {
        assert(lab_link_poll()==LAB_LINK_CONNECTED);
        while (tx<count) {
            memset(buffer,tx+100*side,sizeof buffer);
            if (!lab_link_send(buffer,(tx%2) ? 1 : sizeof buffer)) break;
            ++tx;
        }
        unsigned len;
        while (ms>=delay && (len=lab_link_recv(buffer,sizeof buffer))) {
            assert(len==((rx%2) ? 1 : sizeof buffer));
            for (unsigned i=0;i<len;++i) assert(buffer[i]==rx+100*(1-side));
            ++rx;
        }
        usleep(150);
    }
    /* Both workers must keep the link alive without any foreground polls. */
    unsigned until=ms+(leave==0 ? 125000 : 15000);
    while (ms<until && lab_link_state()==LAB_LINK_CONNECTED) usleep(500);
    assert(lab_link_poll()==LAB_LINK_CONNECTED);
    net->done[side]=1;
    while (!net->done[1-side]) usleep(200);
    if (leave==2) net->silent=1;
    if (side!=leave) {
        wait_state(LAB_LINK_ERROR);
        assert(!strcmp(lab_link_error(),leave==2 ? "CONNECTION LOST" : "OTHER PLAYER LEFT"));
    }
    stop();
    net->done[side]=2;
    while (net->done[1-side]!=2) usleep(200);
}
int main(void)
{
    alarm(45);
    net=mmap(NULL,sizeof *net,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    assert(net!=MAP_FAILED);
    failures();
    int last=2;
#ifdef LAB_TRADE_TEST
    ++last;
#endif
    for (int leave=0;leave<=last;++leave) {
        int pair[2],status;
        assert(!socketpair(AF_UNIX,SOCK_DGRAM,0,pair));
        net->silent=net->done[0]=net->done[1]=0;
        pid_t pid=fork();
        assert(pid>=0);
        side=pid==0;
        fd=pair[side];
        close(pair[1-side]);
        exercise(leave);
        close(fd);
        if (side) _exit(0);
        assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && !WEXITSTATUS(status));
    }
    munmap(net,sizeof *net);
    puts("Lab UDS simulation passed: discovery, retry, queues, idle, both disconnects, timeout, cleanup.");
}
