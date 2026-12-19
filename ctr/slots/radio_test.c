/* Exercise a full move through the two real UDS workers in lab/link_test.c.
 * These stubs represent storage only. The network model drops or duplicates
 * frames and injects stale sessions, short datagrams and service congestion. */
#define _DEFAULT_SOURCE
#include "trade.h"
#include "metadata.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { SIZE=524288, TOKEN=1234 };
static uint8_t expected[SIZE], buffer[SIZE];
static int sender, prepared, finished;
static uint32_t crc;

SlotStatus slot_metadata(const void *data, size_t size, SlotMeta *out)
{
    assert(size==SIZE && !out);
    return memcmp(data,expected,SIZE)==0 ? SLOT_VALID : SLOT_BAD;
}

uint64_t slot_trade_token(void) { assert(!sender); return TOKEN; }

static void verify(const TradeId *id)
{
    assert(id->receiver==TOKEN && id->sender==42 && id->crc==crc);
}

int slot_trade_received(const TradeId *id)
{
    verify(id);
    assert(!sender && !prepared && !finished);
    return 0;
}

int slot_trade_stage(int slot, const TradeId *id, const uint8_t *raw)
{
    verify(id);
    assert(slot==3 && !sender && !prepared && !finished && !memcmp(raw,expected,SIZE));
    return prepared=1;
}

int slot_trade_lock(int slot, const TradeId *id)
{
    verify(id);
    assert(slot==1 && sender && !prepared && !finished);
    return prepared=1;
}

int slot_trade_publish(int slot, const TradeId *id)
{
    verify(id);
    assert(slot==3 && !sender && prepared && !finished);
    return finished=1;
}

int slot_trade_finish(int slot, const TradeId *id)
{
    verify(id);
    assert(slot==1 && sender && prepared && !finished);
    return finished=1;
}

void trade_radio_test(int guest)
{
    sender=guest;
    for (unsigned i=0;i<SIZE;++i) expected[i]=(uint8_t)(143*i+(i>>8));
    if (sender) memcpy(buffer,expected,SIZE);
    crc=trade_crc(expected,SIZE);
    assert(trade_start(sender ? TRADE_SEND : TRADE_RECEIVE,sender ? 1 : 3,NULL,
                       sender ? 42 : 51,buffer));
    const TradeView *v=trade_view();
    while (v->state!=TRADE_DONE) {
        if (v->state==TRADE_ERROR) fprintf(stderr,"Peer %d: %s\n",sender,v->message);
        assert(v->state!=TRADE_ERROR);
        trade_tick(v->state==TRADE_CONFIRM,0);
        usleep(500);
    }
    assert(prepared && finished && v->percent==100 && !memcmp(buffer,expected,SIZE));
    if (!sender) puts("Save trade passed through both UDS workers with packet loss and duplicates.");
}
