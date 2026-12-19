/* Native tests only. Two linked copies of trade.c use the same ordered
 * message API as the UDS worker. A short queue exercises backpressure. */
#include "trade.h"
#include "../lab/link.h"
#include <assert.h>
#include <string.h>

int guest_trade_start(int,int,const TradeId *,uint64_t,uint8_t *);
void guest_trade_tick(int,int);
void guest_trade_close(void);
const TradeView *guest_trade_view(void);

enum { MOCK_BLOCK=7, MOCK_STAGED, MOCK_COMMIT, MOCK_RECEIPT, MOCK_QUEUE=3 };
typedef struct {
    unsigned size;
    uint32_t word[LAB_LINK_MAX/4];
} MockPacket;
typedef struct {
    unsigned head, tail;
    MockPacket packets[MOCK_QUEUE];
} MockQueue;
static MockQueue inbound[2];
static int side, mock_drop, busy_receipts, broken, connected[2];
static uint64_t sequence=100;
static unsigned blocks;

#ifndef MOCK_SIDE
#define MOCK_SIDE(index) (side=(index))
#endif

void lab_link_start_trade(int host)
{
    assert(host==!side);
    connected[side]=1;
}
int lab_link_poll(void)
{
    return !broken && connected[0] && connected[1] ? LAB_LINK_CONNECTED : LAB_LINK_ERROR;
}
const char *lab_link_error(void) { return "MOCK DISCONNECT"; }
void lab_link_close(void) { connected[side]=0; }
int lab_link_idle(void) { return inbound[!side].head==inbound[!side].tail; }
int lab_link_send(const void *data, unsigned size)
{
    assert(size>=48 && size<=LAB_LINK_MAX);
    MockQueue *q=&inbound[!side];
    if (lab_link_poll()!=LAB_LINK_CONNECTED || q->tail-q->head>=MOCK_QUEUE) return 0;
    MockPacket *p=&q->packets[q->tail%MOCK_QUEUE];
    p->size=size;
    memcpy(p->word,data,size);
    if (p->word[1]==MOCK_RECEIPT && busy_receipts) {
        --busy_receipts;
        return 0;
    }
    if (p->word[1]==MOCK_BLOCK) ++blocks;
    if (p->word[1]==(unsigned)mock_drop) broken=1;
    else ++q->tail;
    return 1;
}
unsigned lab_link_recv(void *out, unsigned cap)
{
    MockQueue *q=&inbound[side];
    if (q->head==q->tail) return 0;
    MockPacket *p=&q->packets[q->head++%MOCK_QUEUE];
    assert(p->size<=cap);
    memcpy(out,p->word,p->size);
    return p->size;
}
static const TradeView *mock_view(int idx)
{
    return idx ? guest_trade_view() : trade_view();
}
static void mock_close(void)
{
    MOCK_SIDE(0);
    trade_close();
    MOCK_SIDE(1);
    guest_trade_close();
}
static int mock_start(int slot, uint8_t *data, int src_slot, uint8_t *src, const TradeId *resume)
{
    mock_close();
    mock_drop=busy_receipts=broken=blocks=0;
    memset(inbound,0,sizeof inbound);
    MOCK_SIDE(0);
    if (!trade_start(TRADE_RECEIVE,slot,NULL,++sequence,data)) return 0;
    MOCK_SIDE(1);
    return guest_trade_start(resume ? TRADE_LOCKED : TRADE_SEND,src_slot,resume,++sequence,src);
}
static void mock_tick(void)
{
    MOCK_SIDE(0);
    trade_tick(1,0);
    MOCK_SIDE(1);
    guest_trade_tick(1,0);
}
