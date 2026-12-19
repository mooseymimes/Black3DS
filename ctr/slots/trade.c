/* Local save moves. The UDS worker provides ordered messages and retries.
 * Ownership changes only at the two durable boundaries below:
 *
 *    sender                             receiver
 *    playable -- blocks ------------->  verify and stage (not playable)
 *             <- staged --------------
 *    lock ------ commit ------------->  publish and keep receipt
 *             <- receipt -------------
 *    retire locked copy
 *
 * Before lock, neither a lost connection nor a stale stage changes ownership.
 * After lock, a retry goes only to the original installation. Its receipt
 * decides whether to resend bytes or simply finish the original transaction.
 */
#include "trade.h"
#include "metadata.h"
#include "../lab/link.h"
#include <stdbool.h>
#include <string.h>

enum { SAVE_SIZE=524288, HEADER=48, CHUNK=LAB_LINK_MAX-HEADER };
enum {
    HELLO=1, OFFER, RESUME, REVIEW, REPLAY, ACCEPT,
    BLOCK, STAGED, COMMIT, RECEIPT
};
/* Both peers are little-endian 3DS systems. Only the fixed-width fields
 * and actual block payload are sent, never a pointer or an enum. */
typedef struct {
    uint32_t check, kind, offset, crc;
    uint64_t sender, receiver, send_nonce, recv_nonce;
    uint8_t bytes[CHUNK];
} Frame;
_Static_assert(offsetof(Frame,bytes)==HEADER && sizeof(Frame)==LAB_LINK_MAX,
               "Save trade wire layout");

static struct {
    TradeView view;
    TradeId id;
    uint64_t send_nonce, recv_nonce;
    uint8_t *raw;
    int mode, slot;
    unsigned expect, offset, inactive;
    bool host, accepted, replay, delivered, receipt_queued;
} move;

/* IEEE CRC-32. Verify the whole image including padding, boxes, extra data
 * and the backup save. A separate frame CRC also covers control messages. */
uint32_t trade_crc(const void *data, size_t size)
{
    static const uint32_t table[16]={
        0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c
    };
    const uint8_t *p=data;
    uint32_t crc=~0u;
    while (size--) {
        crc^=*p++;
        crc=(crc>>4)^table[crc&15];
        crc=(crc>>4)^table[crc&15];
    }
    return ~crc;
}

static void show(int state, const char *text)
{
    move.view.state=state;
    move.view.message=text;
    move.inactive=0;
}

static void fail(const char *why)
{
    lab_link_close();
    show(TRADE_ERROR,why);
}

static void done(const char *why)
{
    move.view.percent=100;
    show(TRADE_DONE,why);
}

static unsigned chunk_size(void)
{
    unsigned left=SAVE_SIZE-move.offset;
    return left<CHUNK ? left : CHUNK;
}

static int send_frame(unsigned kind)
{
    Frame f;
    unsigned size=kind==BLOCK ? chunk_size() : 0;
    f.kind=kind;
    f.offset=size ? move.offset : 0;
    f.crc=move.id.crc;
    f.sender=move.id.sender;
    f.receiver=move.id.receiver;
    f.send_nonce=move.send_nonce;
    f.recv_nonce=move.recv_nonce;
    if (size) memcpy(f.bytes,move.raw+move.offset,size);
    f.check=trade_crc((uint8_t *)&f+4,HEADER+size-4);
    return lab_link_send(&f,HEADER+size);
}

/* Only bulk data can fill the eight-entry send queue. We wait for the
 * peer to read and stage every block before sending further controls. */
static void control(unsigned kind)
{
    if (!send_frame(kind)) fail("CONNECTION LOST");
}

static void review(void)
{
    uint64_t pair[]={move.send_nonce,move.recv_nonce,move.id.sender,move.id.receiver};
    move.view.code=1000+trade_crc(pair,sizeof pair)%9000;
    show(TRADE_CONFIRM,move.replay ? "MATCH CODES TO CONFIRM DELIVERY" :
         move.host ? "MATCH CODES TO RECEIVE" : "MATCH CODES TO MOVE THIS SAVE");
    move.expect=ACCEPT;
}

static void receipt(void)
{
    /* A disconnect after publish cannot roll it back. Leave the receipt
     * available even if the other player didn't hear this last message. */
    move.delivered=true;
    move.expect=0;
    show(TRADE_COMMIT,"CONFIRMING DELIVERY");
}

static void approved(void)
{
    if (move.replay) {
        if (move.host) receipt();
        else {
            move.expect=RECEIPT;
            show(TRADE_COMMIT,"CHECKING DELIVERY");
        }
    } else {
        move.expect=move.host ? BLOCK : STAGED;
        show(TRADE_DATA,move.host ? "RECEIVING SAVE" : "SENDING SAVE");
    }
}

static void advance(void)
{
    move.offset+=chunk_size();
    move.view.percent=move.offset*99u/SAVE_SIZE;
    move.inactive=0;
}

static void receive_frame(Frame *f, unsigned size)
{
    const char *invalid="INVALID TRADE DATA";
    if (size<HEADER || f->check!=trade_crc((uint8_t *)f+4,size-4) ||
        (f->kind!=BLOCK && (size!=HEADER || f->offset))) {
        fail(invalid);
        return;
    }
    move.inactive=0;
    if (move.expect==HELLO) {
        if (f->kind!=HELLO || !f->receiver || !f->recv_nonce ||
            f->sender || f->send_nonce || f->crc) {
            fail(invalid);
            return;
        }
        if (move.mode==TRADE_LOCKED && move.id.receiver!=f->receiver) {
            fail("RETRY WITH THE ORIGINAL RECEIVER");
            return;
        }
        move.id.receiver=f->receiver;
        move.recv_nonce=f->recv_nonce;
        move.expect=REVIEW;
        control(move.mode==TRADE_LOCKED ? RESUME : OFFER);
        return;
    }
    if (f->receiver!=move.id.receiver || f->recv_nonce!=move.recv_nonce) {
        fail(invalid);
        return;
    }
    if (move.expect==OFFER) {
        if ((f->kind!=OFFER && f->kind!=RESUME) || !f->sender || !f->send_nonce) {
            fail(invalid);
            return;
        }
        move.id.sender=f->sender;
        move.send_nonce=f->send_nonce;
        move.id.crc=f->crc;
        int prior=slot_trade_received(&move.id);
        if (prior<0) { fail("CANNOT READ TRADE RECORDS"); return; }
        if (prior && f->kind!=RESUME) { fail("START A NEW TRADE"); return; }
        if (!prior && !move.slot) { fail("AN EMPTY CARD IS NEEDED"); return; }
        move.replay=prior!=0;
        review();
        control(move.replay ? REPLAY : REVIEW);
        return;
    }
    if (f->sender!=move.id.sender || f->crc!=move.id.crc || f->send_nonce!=move.send_nonce ||
        (f->kind!=move.expect && !(move.expect==REVIEW && f->kind==REPLAY &&
                                   move.mode==TRADE_LOCKED))) {
        fail(invalid);
        return;
    }
    switch (f->kind) {
    case REVIEW:
    case REPLAY:
        move.replay=f->kind==REPLAY;
        review();
        break;
    case ACCEPT:
        move.accepted=true;
        move.expect=0;
        if (move.view.state==TRADE_WAIT) approved();
        break;
    case BLOCK:
        if (f->offset!=move.offset || size!=HEADER+chunk_size()) {
            fail(invalid);
            return;
        }
        memcpy(move.raw+move.offset,f->bytes,size-HEADER);
        advance();
        if (move.offset==SAVE_SIZE) {
            if (trade_crc(move.raw,SAVE_SIZE)!=move.id.crc ||
                slot_metadata(move.raw,SAVE_SIZE,NULL)!=SLOT_VALID) {
                fail("SAVE VERIFICATION FAILED");
                return;
            }
            if (!slot_trade_stage(move.slot,&move.id,move.raw)) {
                fail("CANNOT STAGE SAVE ON SD CARD");
                return;
            }
            move.expect=COMMIT;
            show(TRADE_COMMIT,"WAITING FOR THE SENDER");
            control(STAGED);
        }
        break;
    case STAGED:
        if (move.offset!=SAVE_SIZE) { fail(invalid); return; }
        if (move.mode!=TRADE_LOCKED && !slot_trade_lock(move.slot,&move.id)) {
            fail("CANNOT LOCK THIS SAVE");
            return;
        }
        move.mode=TRADE_LOCKED;
        move.expect=RECEIPT;
        show(TRADE_COMMIT,"WAITING FOR DELIVERY");
        control(COMMIT);
        break;
    case COMMIT:
        if (!slot_trade_publish(move.slot,&move.id)) {
            fail("CHECK SD CARD AND RETRY");
            return;
        }
        receipt();
        break;
    case RECEIPT:
        if (!slot_trade_finish(move.slot,&move.id)) {
            fail("SAVE DELIVERED. RETRY TO FINISH");
            return;
        }
        done("SAVE DELIVERED");
        break;
    default:
        fail(invalid);
    }
}

void trade_close(void)
{
    lab_link_close();
    memset(&move,0,sizeof move);
}

const TradeView *trade_view(void) { return &move.view; }

int trade_start(int mode, int slot, const TradeId *resume, uint64_t nonce, uint8_t *raw)
{
    trade_close();
    move.mode=mode;
    move.host=mode==TRADE_RECEIVE;
    move.slot=slot;
    move.raw=raw;
    if (mode<TRADE_SEND || mode>TRADE_LOCKED || slot<0 || (!move.host && !slot) ||
        !nonce || !raw || ((mode==TRADE_LOCKED)!=(resume!=NULL))) {
        fail("CANNOT START SAVE TRADE");
        return 0;
    }
    if (move.host) {
        move.id.receiver=slot_trade_token();
        if (!move.id.receiver) { fail("CANNOT OPEN TRADE RECORDS"); return 0; }
        move.recv_nonce=nonce;
        show(TRADE_SCAN,"WAITING FOR A SENDER");
    } else {
        move.send_nonce=nonce;
        move.id=resume ? *resume : (TradeId){nonce,0,trade_crc(raw,SAVE_SIZE)};
        if ((resume && (!resume->sender || !resume->receiver ||
                        resume->crc!=trade_crc(raw,SAVE_SIZE))) ||
            slot_metadata(raw,SAVE_SIZE,NULL)!=SLOT_VALID) {
            fail("CANNOT VERIFY THIS SAVE");
            return 0;
        }
        show(TRADE_SCAN,"LOOKING FOR A RECEIVER");
    }
    lab_link_start_trade(move.host);
    return 1;
}

void trade_tick(int accept, int cancel)
{
    if (!move.raw || move.view.state>=TRADE_DONE) return;
    if (cancel && move.view.state!=TRADE_COMMIT) {
        fail("TRADE CANCELED");
        return;
    }
    int link=lab_link_poll();
    /* The worker can establish a connection and queue HELLO at any point.
     * Don't drain that queue until this thread has armed the handshake. */
    if (link!=LAB_LINK_CONNECTED && link!=LAB_LINK_ERROR) return;
    if (link==LAB_LINK_CONNECTED && move.view.state==TRADE_SCAN && !move.expect) {
        move.expect=move.host ? OFFER : HELLO;
        if (move.host) control(HELLO);
    }
    /* An input from the scan screen must not accept a newly arrived code. */
    if (accept && move.view.state==TRADE_CONFIRM && link==LAB_LINK_CONNECTED) {
        show(TRADE_WAIT,"WAITING FOR THE OTHER PLAYER");
        control(ACCEPT);
        if (move.view.state==TRADE_WAIT && move.accepted) approved();
    }
    if (move.view.state==TRADE_ERROR) return;
    /* The last receipt may already be queued when the peer disconnects. */
    for (unsigned i=0;i<8 && !move.delivered;++i) {
        Frame f;
        unsigned size=lab_link_recv(&f,sizeof f);
        if (!size) break;
        receive_frame(&f,size);
        if (move.view.state>=TRADE_DONE) return;
    }
    /* Bound stalls during transfer even if the remote radio is sending
     * keepalives while the other game has stopped processing messages. */
    bool stalled=(move.view.state==TRADE_DATA || move.view.state==TRADE_COMMIT ||
                  (move.view.state==TRADE_SCAN && move.expect)) && ++move.inactive>1800;
    if (move.delivered) {
        /* A busy queue has not taken ownership of the receipt yet. Retry
         * until accepted, then leave retransmission to the UDS worker. */
        if (!move.receipt_queued && link==LAB_LINK_CONNECTED)
            move.receipt_queued=send_frame(RECEIPT);
        if (move.receipt_queued && lab_link_idle())
            done(move.replay ? "DELIVERY CONFIRMED" : "SAVE RECEIVED");
        else if (link==LAB_LINK_ERROR || stalled) done("SAVED. RETRY IF SENDER IS LOCKED");
        return;
    }
    if (link==LAB_LINK_ERROR || stalled) {
        fail(move.mode==TRADE_LOCKED ? "RETRY WITH THE ORIGINAL RECEIVER" :
             stalled ? "TRADE TIMED OUT" : lab_link_error());
        return;
    }
    if (!move.host && move.view.state==TRADE_DATA) {
        for (unsigned i=0;i<8 && move.offset<SAVE_SIZE;++i) {
            if (!send_frame(BLOCK)) break;
            advance();
        }
    }
}
