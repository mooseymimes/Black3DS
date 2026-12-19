/* Paired protocol and fault-injection tests. The SD integration test uses
 * the same mock transport with real filesystem callbacks and a game save. */
#include "trade_mock.h"
#include "metadata.h"
#include <stdio.h>

enum { BYTES=524288, BAD_LOOKUP=1, BAD_STAGE, BAD_LOCK, BAD_PUBLISH, BAD_FINISH };
static uint8_t source[BYTES], incoming[BYTES], published[BYTES];
static int playable, locked, staged, delivered, receipt, fault;
static uint64_t destination;
static TradeId journal, pending;

static int same(const TradeId *a, const TradeId *b)
{
    return a->sender==b->sender && a->receiver==b->receiver && a->crc==b->crc;
}

SlotStatus slot_metadata(const void *data, size_t size, SlotMeta *out)
{
    assert(size==BYTES && !out);
    return *(const uint8_t *)data ? SLOT_VALID : SLOT_BAD;
}

uint64_t slot_trade_token(void)
{
    assert(!side);
    return destination;
}

int slot_trade_received(const TradeId *id)
{
    assert(!side && id->receiver==destination);
    if (fault==BAD_LOOKUP) return -1;
    return receipt && same(&journal,id);
}

int slot_trade_stage(int slot, const TradeId *id, const uint8_t *raw)
{
    assert(!side && slot==3 && !delivered && !receipt && !staged);
    assert(raw==incoming && !memcmp(raw,source,BYTES));
    assert(id->receiver==destination && id->crc==trade_crc(raw,BYTES));
    if (fault==BAD_STAGE) return 0;
    staged=1;
    pending=*id;
    return 1;
}

int slot_trade_lock(int slot, const TradeId *id)
{
    assert(side && slot==2 && playable && !locked && !delivered);
    assert(staged && same(&pending,id));
    if (fault==BAD_LOCK) return 0;
    locked=1;
    playable=0;
    journal=*id;
    return 1;
}

int slot_trade_publish(int slot, const TradeId *id)
{
    assert(!side && slot==3 && staged && !delivered && !receipt);
    assert(!playable && locked && same(&journal,id) && same(&pending,id));
    if (fault==BAD_PUBLISH) return 0;
    memcpy(published,incoming,BYTES);
    receipt=delivered=1;
    staged=0;
    return 1;
}

int slot_trade_finish(int slot, const TradeId *id)
{
    assert(side && slot==2 && locked && !playable && receipt);
    assert(same(&journal,id));
    if (fault==BAD_FINISH) return 0;
    locked=0;
    return 1;
}

static void reset(void)
{
    mock_close();
    memset(incoming,0,BYTES);
    memset(published,0,BYTES);
    playable=1;
    locked=staged=delivered=receipt=fault=0;
    destination=UINT64_C(0x8337ded123456789);
}

static void start(int slot)
{
    staged=0; /* An abandoned .part file has no ownership. */
    assert(mock_start(slot,incoming,2,source,locked ? &journal : NULL));
}

static void run(void)
{
    for (int i=0;i<3000;++i) {
        if (mock_view(0)->state>=TRADE_DONE && mock_view(1)->state>=TRADE_DONE) return;
        mock_tick();
        assert(mock_view(0)->percent<=100 && mock_view(1)->percent<=100);
        assert(playable+delivered<=1 && (playable || locked || delivered || receipt));
    }
    assert(0 && "trade stalled");
}

static void confirm(void)
{
    for (int i=0;i<5;++i) {
        side=0;
        trade_tick(0,0);
        side=1;
        guest_trade_tick(0,0);
    }
    assert(mock_view(0)->state==TRADE_CONFIRM && mock_view(1)->state==TRADE_CONFIRM);
    assert(mock_view(0)->code>=1000 && mock_view(0)->code<=9999);
    assert(mock_view(0)->code==mock_view(1)->code);
}

static void successful(void)
{
    assert(mock_view(0)->state==TRADE_DONE && mock_view(1)->state==TRADE_DONE);
    assert(!playable && !locked && receipt && delivered && !memcmp(published,source,BYTES));
}

static void ownership(void)
{
    reset();
    start(3);
    confirm();
    unsigned code=mock_view(0)->code;
    side=0;
    trade_tick(1,0);
    side=1;
    guest_trade_tick(0,0);
    assert(mock_view(0)->state==TRADE_WAIT && mock_view(1)->state==TRADE_CONFIRM);
    guest_trade_tick(0,1);
    run();
    assert(!blocks && playable && !locked && !staged);
    start(3);
    confirm();
    assert(mock_view(0)->code!=code);
    busy_receipts=5;
    run();
    successful();
    assert(blocks>512 && !busy_receipts);
    reset();
    start(0);
    run();
    assert(!blocks && playable && mock_view(0)->state==TRADE_ERROR);
}

static void interruptions(void)
{
    for (int i=MOCK_BLOCK;i<=MOCK_RECEIPT;++i) {
        reset();
        start(3);
        mock_drop=i;
        run();
        assert(mock_view(1)->state==TRADE_ERROR);
        assert(playable==(i<MOCK_COMMIT) && locked==(i>=MOCK_COMMIT));
        assert(delivered==(i==MOCK_RECEIPT));
        if (locked) {
            ++destination;
            start(3);
            run();
            assert(locked && !blocks && mock_view(1)->state==TRADE_ERROR);
            --destination;
        }
        start(delivered ? 0 : 3);
        run();
        successful();
        assert((blocks==0)==(i==MOCK_RECEIPT));
    }
    for (int i=BAD_LOOKUP;i<=BAD_FINISH;++i) {
        reset();
        start(3);
        fault=i;
        run();
        assert(playable==(i<BAD_PUBLISH) && locked==(i>=BAD_PUBLISH));
        assert(delivered==(i==BAD_FINISH));
        fault=0;
        start(3);
        run();
        successful();
        assert((blocks==0)==(i==BAD_FINISH));
    }
    /* Lost receipt. Even after the received save leaves that console, the
     * same move ID can only re-confirm a receipt, never republish a save. */
    reset();
    start(3);
    mock_drop=MOCK_RECEIPT;
    run();
    assert(delivered && locked);
    delivered=0;
    start(3);
    run();
    assert(!blocks && !delivered && !locked && mock_view(1)->state==TRADE_DONE);
}

static MockPacket *next_packet(int index, unsigned kind)
{
    MockQueue *q=&inbound[index];
    for (int i=0;i<1000;++i) {
        MockPacket *p=&q->packets[q->head%MOCK_QUEUE];
        if (q->tail!=q->head && p->word[1]==kind) return p;
        if (index==0) mock_tick();
        else {
            side=1;
            guest_trade_tick(1,0);
            side=0;
            trade_tick(1,0);
        }
    }
    assert(0);
    return NULL;
}

static void corrupt(void)
{
    for (int i=0;i<6;++i) {
        reset();
        start(3);
        MockPacket *p=i==5 ? next_packet(1,MOCK_RECEIPT) : next_packet(0,MOCK_BLOCK);
        if (i==0) p->size=3;
        else if (i==1) p->word[12]^=16;       /* invalid frame CRC */
        else {
            if (i==2) p->word[12]^=4;        /* valid frame, invalid save CRC */
            if (i==3) ++p->word[2];          /* noncontiguous block */
            if (i==4) ++p->word[8];          /* stale connection */
            if (i==5) ++p->word[4];          /* receipt for another save */
            p->word[0]=trade_crc(p->word+1,p->size-4);
        }
        run();
        assert(!staged && playable==(i!=5) && locked==(i==5) && delivered==(i==5));
    }
    /* Cancellation while data is still flowing, and a stalled peer whose
     * worker is sending keepalives without draining application messages. */
    reset();
    start(3);
    next_packet(0,MOCK_BLOCK);
    side=0;
    trade_tick(0,1);
    run();
    assert(playable && !staged);
    start(3);
    next_packet(0,MOCK_BLOCK);
    side=1;
    for (int i=0;i<2000;++i) guest_trade_tick(0,0);
    assert(mock_view(1)->state==TRADE_ERROR && playable);
}

int main(void)
{
    assert(trade_crc("123456789",9)==0xcbf43926);
    for (unsigned i=0;i<BYTES;++i) source[i]=(uint8_t)(1+i*3+(i>>12));
    reset();
    source[0]=0;
    assert(!mock_start(3,incoming,2,source,NULL) && playable);
    source[0]=1;
    ownership();
    interruptions();
    corrupt();
    mock_close();
    puts("Save trade passed: consent, 512 KiB, corruption, SD errors, cuts, retry and receipt replay.");
}
