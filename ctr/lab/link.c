/* Local 3DS wireless. Only this worker touches NWM::UDS. Scanning and
 * connecting can block, and battle overlays can stall the game thread. */
#include "link.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef LAB_LINK_TEST
#include <3ds.h>
#endif

enum {
    COMM_ID = 0x424C4133, CHANNEL = 1, PROTOCOL = 4, SLOTS = 8,
    TRADE_COMM_ID = 0x42535431, TRADE_PROTOCOL = 1,
    RESEND_MS = 100, PING_MS = 500, TIMEOUT_MS = 12000
};
static const char version_error[] = "USE THE SAME BUILD ON BOTH SYSTEMS";
typedef struct { uint32_t id, version, session; } Beacon;
typedef struct { Beacon room; uint32_t sequence, ack; } Header;
_Static_assert(sizeof(Header)==20 && sizeof(Header)+LAB_LINK_MAX<=UDS_DATAFRAME_MAXSIZE,
               "Lab messages must fit one UDS frame");

/* Single producer and single consumer per queue. A sender retains ownership
 * of its oldest outgoing slot until the peer confirms receipt. */
typedef struct { unsigned size; uint8_t data[LAB_LINK_MAX]; } Message;
typedef struct { unsigned head, tail; Message slot[SLOTS]; } Queue;
typedef struct {
    int state, stop;
    const char *error;
    Queue tx, rx;
    bool host, bound;
    udsBindContext binding;
    Beacon room;
    uint32_t sent, received;
    uint64_t last_rx, next_tx, retry;
    bool ack;
} Radio;
static Radio radio;
static Thread worker;
static int pending;
static bool running, registered, pending_trade;

#define acquire(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define publish(p,v) __atomic_store_n((p),(v),__ATOMIC_RELEASE)

static int enqueue(Queue *q, const void *src, unsigned size)
{
    unsigned tail=acquire(&q->tail);
    if (tail-acquire(&q->head)>=SLOTS) return 0;
    Message *m=&q->slot[tail%SLOTS];
    memcpy(m->data,src,size);
    m->size=size;
    publish(&q->tail,tail+1);
    return 1;
}

static Message *front(Queue *q)
{
    unsigned head=acquire(&q->head);
    return head==acquire(&q->tail) ? NULL : &q->slot[head%SLOTS];
}

static void pop(Queue *q)
{
    unsigned head=acquire(&q->head);
    publish(&q->head,head+1);
}

static uint64_t now_ms(void)
{
    return svcGetSystemTick()/(SYSCLOCK_ARM11/1000);
}

static const char *room_pass(const Radio *r)
{
    return r->room.id==TRADE_COMM_ID ? "Black3DS Save Trade" : "Black3DS Battle Lab";
}

static const char *create_room(Radio *r)
{
    udsNetworkStruct net;
    const char *pass=room_pass(r);
    udsGenerateDefaultNetworkStruct(&net,r->room.id,0,2);
    if (R_FAILED(udsCreateNetwork(&net,pass,strlen(pass)+1,&r->binding,CHANNEL,
                                  UDS_DEFAULT_RECVBUFSIZE)))
        return "CANNOT HOST. CHECK WIRELESS";
    r->bound=true;
    udsEjectSpectator();
    r->room.session=(uint32_t)svcGetSystemTick()|1u;
    if (R_FAILED(udsSetApplicationData(&r->room,sizeof r->room)))
        return "CANNOT ADVERTISE ROOM";
    return NULL;
}

static const char *find_room(Radio *r)
{
    const char *pass=room_pass(r);
    unsigned attempts=0;
    const char *error=NULL;
    void *scan=malloc(0x4000);
    if (!scan) return "OUT OF MEMORY";
    while (!acquire(&r->stop)) {
        udsNetworkScanInfo *list=NULL;
        size_t count=0;
        if (R_FAILED(udsScanBeacons(scan,0x4000,&list,&count,r->room.id,0,NULL,false)))
            error="CANNOT SEARCH. CHECK WIRELESS";
        bool incompatible=false;
        for (size_t i=0; !error && i<count && !acquire(&r->stop); ++i) {
            const udsNetworkStruct *net=&list[i].network;
            if (net->max_nodes!=2 || net->total_nodes!=1) continue;
            size_t len=0;
            Beacon room;
            if (R_FAILED(udsGetNetworkStructApplicationData(net,&room,sizeof room,&len))
                || len!=sizeof room || room.id!=r->room.id || !room.session) continue;
            if (room.version!=r->room.version) { incompatible=true; continue; }
            if (R_SUCCEEDED(udsConnectNetwork(net,pass,strlen(pass)+1,&r->binding,
                  UDS_HOST_NETWORKNODEID,UDSCONTYPE_Client,CHANNEL,UDS_DEFAULT_RECVBUFSIZE))) {
                r->bound=true;
                r->room=room;
                break;
            }
            if (++attempts==4) error="COULD NOT JOIN. TRY AGAIN";
        }
        free(list);
        if (error || r->bound) break;
        if (incompatible && !attempts) { error=version_error; break; }
        for (int i=0; i<15 && !acquire(&r->stop); ++i) svcSleepThread(20000000);
    }
    free(scan);
    return error;
}

/* Stop-and-wait in each direction. A heartbeat or ACK carries sequence zero.
 * Old, reordered or duplicate packets may trigger a fresh ACK but never add
 * a second input. Backpressure leaves the sender retrying the same message. */
static const char *receive(Radio *r, uint64_t now)
{
    uint32_t buf[(UDS_DATAFRAME_MAXSIZE+3)/4];
    for (unsigned i=0; i<16; ++i) {
        size_t size=0;
        uint16_t source=0;
        if (R_FAILED(udsPullPacket(&r->binding,buf,UDS_DATAFRAME_MAXSIZE,&size,&source)))
            return "WIRELESS RECEIVE FAILED";
        if (!size) break;
        Header h;
        if (source!=(r->host ? 2 : 1) || size<sizeof h || size>sizeof h+LAB_LINK_MAX)
            continue;
        memcpy(&h,buf,sizeof h);
        if (h.room.id!=r->room.id || h.room.session!=r->room.session) continue;
        if (h.room.version!=r->room.version) return version_error;
        unsigned len=(unsigned)(size-sizeof h);
        if (!!h.sequence!=!!len) continue;
        r->last_rx=now;
        if (acquire(&r->state)!=LAB_LINK_CONNECTED) {
            if (r->host) udsSetNewConnectionsBlocked(true,true,false);
            publish(&r->state,LAB_LINK_CONNECTED);
        }
        if (r->retry && h.ack==r->sent) {
            pop(&r->tx);
            r->retry=0;
        }
        if (h.sequence) {
            if (h.sequence==r->received+1 && enqueue(&r->rx,(uint8_t*)buf+sizeof h,len))
                r->received=h.sequence;
            r->ack=true;
        }
    }
    return NULL;
}

static const char *transmit(Radio *r, uint64_t now)
{
    Message *m=front(&r->tx);
    bool data=m && now>=r->retry;
    if (!data && !r->ack && now<r->next_tx) return NULL;
    Header h={r->room,0,r->received};
    unsigned size=sizeof h;
    uint32_t buf[(sizeof h+LAB_LINK_MAX)/4];
    if (data) {
        h.sequence=r->sent+(r->retry==0);
        memcpy((uint8_t*)buf+size,m->data,m->size);
        size+=m->size;
    }
    memcpy(buf,&h,sizeof h);
    Result rc=udsSendTo(r->host ? 2 : 1,CHANNEL,UDS_SENDFLAG_Default,buf,size);
    if (R_FAILED(rc)) {
        /* The service queue can be temporarily full. */
        return (uint32_t)rc==0xc86113f0u ? NULL : "WIRELESS SEND FAILED";
    }
    if (data) {
        r->sent=h.sequence;
        r->retry=now+RESEND_MS;
    }
    r->next_tx=now+PING_MS;
    r->ack=false;
    return NULL;
}

static const char *exchange(Radio *r)
{
    bool paired=false;
    uint64_t check=0;
    r->last_rx=now_ms();
    while (!acquire(&r->stop)) {
        uint64_t now=now_ms();
        const char *error=receive(r,now);
        if (error) return error;
        if (now>=check) {
            udsConnectionStatus status;
            if (R_FAILED(udsGetConnectionStatus(&status))) return "CHECK WIRELESS";
            bool present=status.total_nodes==2 && (status.node_bitmask&3u)==3u;
            if (paired && !present) return "OTHER PLAYER LEFT";
            if (!paired && present) r->last_rx=now;
            paired=present;
            check=now+(paired ? 250 : 100);
        }
        if ((paired || !r->host) && now-r->last_rx>=TIMEOUT_MS)
            return "CONNECTION LOST";
        if (paired && (error=transmit(r,now))) return error;
        svcSleepThread(paired ? 8000000 : 25000000);
    }
    return NULL;
}

static void run_radio(void *arg)
{
    Radio *r=arg;
    const char *error="CHECK WIRELESS AND TRY AGAIN";
    /* One page-aligned block for the default bind, as in libctru's UDS demo.
     * Use an app alias in the beacon instead of the console owner's name. */
    if (R_SUCCEEDED(udsInit(0x3000,r->room.id==TRADE_COMM_ID ? "Save Trade" : "Battle Lab"))) {
        error=r->host ? create_room(r) : find_room(r);
        if (!error && !acquire(&r->stop)) error=exchange(r);
        if (r->bound) {
            if (r->host) udsDestroyNetwork();
            else udsDisconnectNetwork();
            udsUnbind(&r->binding);
        }
        udsExit();
    }
    if (error) {
        r->error=error;
        publish(&r->state,LAB_LINK_ERROR);
    }
}

static void reap(uint64_t timeout)
{
    if (worker && R_SUCCEEDED(threadJoin(worker,timeout))) {
        threadFree(worker);
        worker=NULL;
    }
}

void lab_link_close(void)
{
    pending=LAB_LINK_OFF;
    running=false;
    publish(&radio.stop,1);
    reap(0);
}

static void shutdown_radio(void)
{
    lab_link_close();
    reap(UINT64_MAX);
}

int lab_link_state(void)
{
    return running ? acquire(&radio.state) : pending;
}

const char *lab_link_error(void)
{
    if (lab_link_state()!=LAB_LINK_ERROR) return "";
    return running ? radio.error : version_error;
}

int lab_link_poll(void)
{
    /* Cancel is immediate even during a scan. A new room starts only when
     * the preceding worker has fully released its bind and UDS session. */
    if (!running) {
        reap(0);
        if (!worker && (pending==LAB_LINK_HOSTING || pending==LAB_LINK_SEARCHING)) {
            memset(&radio,0,sizeof radio);
            radio.host=pending==LAB_LINK_HOSTING;
            radio.room=pending_trade ? (Beacon){TRADE_COMM_ID,TRADE_PROTOCOL,0}
                                     : (Beacon){COMM_ID,PROTOCOL,0};
            radio.state=pending;
            pending=LAB_LINK_OFF;
            running=true;
            if (!registered) registered=atexit(shutdown_radio)==0;
            if (registered) worker=threadCreate(run_radio,&radio,24576,0x2f,0,false);
            if (!worker) {
                radio.error="CANNOT START WIRELESS";
                radio.state=LAB_LINK_ERROR;
            }
        }
    }
    return lab_link_state();
}

static void start_room(int host, bool trade)
{
    lab_link_close();
    pending_trade=trade;
    pending=host ? LAB_LINK_HOSTING : LAB_LINK_SEARCHING;
    lab_link_poll();
}

void lab_link_start(int host) { start_room(host,false); }
void lab_link_start_trade(int host) { start_room(host,true); }

int lab_link_send(const void *data, unsigned size)
{
    return data && size && size<=LAB_LINK_MAX && lab_link_state()==LAB_LINK_CONNECTED
        && enqueue(&radio.tx,data,size);
}

int lab_link_idle(void)
{
    return lab_link_state()==LAB_LINK_CONNECTED && !front(&radio.tx);
}

unsigned lab_link_recv(void *out, unsigned capacity)
{
    if (!running) return 0;
    Message *m=front(&radio.rx);
    if (!m) return 0;
    unsigned size=m->size;
    if (!out || size>capacity) {
        lab_link_close();
        pending=LAB_LINK_ERROR;
        return 0;
    }
    memcpy(out,m->data,size);
    pop(&radio.rx);
    return size;
}
