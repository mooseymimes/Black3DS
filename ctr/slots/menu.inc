/* Included by graphics_draw.inc. The title is still alive underneath.
 * Only the title tick switches the chip, after a selection or on exit.
 * No save buffer survives the transition into a game or a Lab battle. */
#include "store.h"

extern int bw_slots_current(void);
extern int bw_arm7_backup_flush(void);
extern int bw_arm7_backup_dirty(void);
extern int bw_cards_choose(int n,int start_new);
extern void bw_slots_own(void);
extern void GFL_USE_PlaySeDefaultVolume(unsigned);

enum { CARDS_LIST, CARDS_DELETE, CARDS_FLY, CARDS_LINK, CARDS_NOTICE };
enum { HOLD_FRAMES=60, LIFT=42, CARD_LEFT=5, CARD_STEP=83, CARD_WIDTH=80 };
static struct {
    bool open, dirty, changed, back, play, receive, pressing, armed, dragged;
    int focus, screen, hold, lift, x0, y0, fly, target;
    unsigned clock, sound;
    Card list[CARD_COUNT];
    uint8_t *buffer;
    const char *notice;
} cards;

static Card *chosen(void) { return &cards.list[cards.focus]; }

void cards_reset(void)
{
    if (cards.screen==CARDS_LINK) trade_close();
    free(cards.buffer);
    memset(&cards,0,sizeof cards);
}

static void card_screen(int screen)
{
    cards.screen=screen;
    cards.dirty=true;
    cards.pressing=cards.armed=cards.dragged=false;
    cards.hold=cards.lift=0;
}

static void card_notice(const char *message)
{
    card_screen(CARDS_NOTICE);
    cards.notice=message;
}

static bool card_scan(void)
{
    if (!cards.buffer || !cards_recover()) {
        /* A failed publication may have already moved the active file.
         * Never go back to its cached Continue row. */
        if (cards.screen==CARDS_LINK) trade_close();
        if (cards.buffer) cards.changed=true;
        for (int i=0;i<CARD_COUNT;i++) cards.list[i]=(Card){.state=CARD_ERROR};
        card_notice("CHECK SD CARD AND RESTART");
        return false;
    }
    for (int i=0;i<CARD_COUNT;i++) {
        Card c=card_read(i+1,cards.buffer);
        if (c.state!=cards.list[i].state || c.crc!=cards.list[i].crc) cards.changed=true;
        cards.list[i]=c;
    }
    return true;
}

static bool card_unchanged(void)
{
    Card current=card_read(cards.focus+1,cards.buffer);
    if (current.state==chosen()->state && current.crc==chosen()->crc) return true;
    if (card_scan()) card_notice("CARD CHANGED. PLEASE TRY AGAIN");
    return false;
}

/* 0 = normal title, 1 = stay in the overlay, 2 = enter game,
 * 3 = recreate the native Continue row after a file change. */
int cards_title_tick(int enter)
{
    if (enter) {
        cards_reset();
        cards.open=cards.dirty=true;
        int n=bw_slots_current();
        cards.focus=n>=1 && n<=CARD_COUNT ? n-1 : 0;
        if (!bw_arm7_backup_flush() && !bw_arm7_backup_dirty())
            cards.buffer=malloc(CARD_BYTES);
        card_scan();
        cards.changed=false;
        graphics_event("cards open",cards.focus+1);
        return 1;
    }
    if (!cards.open) return 0;
    if (cards.sound) {
        GFL_USE_PlaySeDefaultVolume(cards.sound);
        cards.sound=0;
    }
    if (cards.back) {
        bool changed=cards.changed;
        if (changed) {
            /* Keep Continue on a playable card if the active one left. */
            int n=bw_slots_current();
            bool reloaded=false;
            if (n<1 || n>CARD_COUNT || cards.list[n-1].state!=CARD_READY) {
                for (int i=0;i<CARD_COUNT;i++) if (cards.list[i].state==CARD_READY) {
                    reloaded=bw_cards_choose(i+1,0)!=0;
                    break;
                }
            }
            if (!reloaded) bw_slots_own();
        }
        cards_reset();
        return changed ? 3 : 1;
    }
    if (cards.play) {
        cards.play=false;
        if (!card_unchanged()) return 1;
        int n=cards.focus+1;
        bool fresh=chosen()->state==CARD_FREE;
        if (!bw_cards_choose(n,fresh)) {
            cards.changed=true;
            card_notice("COULD NOT LOAD THIS CARD");
            return 1;
        }
        graphics_event(fresh ? "cards new" : "cards play",n);
        cards_reset();
        return 2;
    }
    return 1;
}

static void card_link(bool receive)
{
    Card *c=chosen();
    int target=cards.focus+1;
    int mode=c->state==CARD_HELD ? TRADE_LOCKED : TRADE_SEND;
    if (receive) {
        mode=TRADE_RECEIVE;
        if (c->state!=CARD_FREE) {
            target=0; /* full console can still send a missing receipt */
            for (int i=0;i<CARD_COUNT;i++) if (cards.list[i].state==CARD_FREE) {
                cards.focus=i;
                target=i+1;
                break;
            }
        }
    }
    if (!cards.buffer || (target && !card_unchanged())) return;
    cards.receive=receive;
    cards.target=target;
    card_screen(CARDS_LINK);
    trade_start(mode,target,mode==TRADE_LOCKED ? &c->id : NULL,card_nonce(),cards.buffer);
    graphics_event(receive ? "cards receive" : "cards send",target);
}

static void card_choose(void)
{
    int state=chosen()->state;
    if (state==CARD_HELD) card_link(false);
    else if (state==CARD_ERROR) card_notice("CHECK SD CARD AND RESTART");
    else if (state==CARD_DAMAGED) card_notice("NO VALID SAVE. BACK UP BEFORE DELETING");
    else cards.play=true;
}

static void card_swipe(unsigned raw,unsigned down,int x,int y)
{
    if ((down&G_TOUCH) && y>=24 && y<162 && x>=CARD_LEFT &&
        (x-CARD_LEFT)%CARD_STEP<CARD_WIDTH && x<CARD_LEFT+CARD_STEP*CARD_COUNT) {
        int i=(x-CARD_LEFT)/CARD_STEP;
        cards.pressing=true;
        cards.armed=i==cards.focus;
        if (!cards.armed) cards.sound=0x548;
        cards.focus=i;
        cards.x0=x;
        cards.y0=y;
        cards.dragged=false;
    }
    if (!cards.pressing) return;
    cards.dirty=true;
    if (raw&G_TOUCH) {
        int rise=cards.y0-y, side=abs(x-cards.x0);
        if (rise>5 || rise< -5 || side>5) cards.dragged=true;
        if (side>38) {
            cards.pressing=false;
            cards.lift=0;
        } else if (chosen()->state==CARD_READY || chosen()->state==CARD_HELD) {
            cards.lift=rise<0 ? 0 : rise>110 ? 110 : rise;
        }
        return;
    }
    cards.pressing=false;
    if (cards.lift>=LIFT) {
        int lift=cards.lift;
        card_screen(CARDS_FLY);
        cards.fly=0;
        cards.lift=lift;
        cards.sound=0x54c;
    } else if (!cards.dragged && cards.armed) card_choose();
    else cards.lift=0;
}

static bool cards_poll(unsigned raw,unsigned down,int x,int y)
{
    if (!cards.open) return false;
    cards.clock++;
    bool footer=(down&G_TOUCH) && y>=168;
    bool cancel=(down&G_B) || (footer && x>=199);
    bool accept=(down&G_A) || (footer && x<100);
    if (down || !(cards.clock%6)) cards.dirty=true;
    switch (cards.screen) {
    case CARDS_FLY:
        cards.dirty=true;
        cards.lift+=4+cards.fly;
        if (cancel) card_screen(CARDS_LIST);
        else if (++cards.fly>=20) card_link(false);
        break;
    case CARDS_LINK: {
        int state=trade_view()->state;
        if (state==TRADE_DONE || state==TRADE_ERROR) {
            if (accept || cancel) {
                trade_close();
                card_screen(CARDS_LIST);
                card_scan();
            }
        } else {
            unsigned percent=trade_view()->percent;
            trade_tick(accept,cancel);
            /* The byte buffer is no longer needed after the last receipt.
             * Show the new owner their actual trainer and party right away. */
            if (trade_view()->state==TRADE_DONE && !card_scan()) break;
            if (trade_view()->state!=state || trade_view()->percent!=percent) cards.dirty=true;
        }
        break;
    }
    case CARDS_DELETE:
        if (cancel) { card_screen(CARDS_LIST); break; }
        if (accept) cards.armed=true;
        if (!cards.armed) break;
        cards.dirty=true;
        if (!(raw&G_A) && !((raw&G_TOUCH) && y>=168 && x<100)) {
            cards.armed=false;
            cards.hold=0;
        } else if (++cards.hold==HOLD_FRAMES) {
            bool ok=card_erase(cards.focus+1,chosen(),cards.buffer);
            cards.changed=true;
            if (card_scan()) card_notice(ok ? "SAVE DELETED" : "DELETE FAILED. CHECK SD CARD");
        }
        break;
    case CARDS_NOTICE:
        if (cancel || accept || (down&G_TOUCH)) card_screen(CARDS_LIST);
        break;
    default:
        if (cancel) { cards.back=true; cards.sound=0x551; break; }
        if (cards.pressing || ((down&G_TOUCH) && !footer)) {
            card_swipe(raw,down,x,y);
            break;
        }
        if (down&(G_LEFT|G_RIGHT)) {
            cards.focus=(cards.focus+(down&G_LEFT ? 2 : 1))%CARD_COUNT;
            cards.sound=0x548;
        } else if ((down&G_Y) || (footer && x>=73 && x<143)) {
            if (cards.buffer) card_link(true);
        } else if ((down&G_X) || (footer && x>=143 && x<199)) {
            int state=chosen()->state;
            if (state==CARD_READY || state==CARD_DAMAGED) card_screen(CARDS_DELETE);
        } else if ((down&G_A) || (footer && x<73)) card_choose();
        break;
    }
    return true;
}

#include "draw.inc"
