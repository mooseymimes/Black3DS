/* Both consoles run Black. Team zero is always the host, team one the
 * visitor. Only the view and which trainer takes local input differ. */
#include "session.h"
#include "link.h"
#include <string.h>

LabMatch lab_match;
LabSession lab_session;
#define S lab_session

/* Every field is a byte or an explicit little-endian quantity. No engine
 * objects, pointers, native action words or compiler padding travel over UDS. */
enum { OFFER=1, TEAM, START, CHOICES, RESULT, CONFIRM, SCENE, FIFO_SIZE=8 };
typedef struct { uint8_t lo, hi; } Word;
typedef struct { Word lo, hi; } Dword;
typedef struct { Dword index; uint8_t code; } Scene;
typedef struct { LabRules rules; uint8_t quick, size, level; } Offer;
typedef struct {
    uint8_t mode, size, level, items, varied;
    Word picks[6];
} Side;
typedef struct { Word species; uint8_t level; Word item, moves[4]; } Recipe;
typedef struct {
    Dword roll, seed;
    Side host;
    uint8_t count[2];
    Recipe team[2][6];
} Start;
typedef struct {
    uint8_t sequence, count, replace, turn;
    Dword check;
    LabReply actions[2];
} Choices;
typedef struct {
    uint8_t type;
    union {
        Offer offer;
        Side side;
        Start start;
        Choices choices;
        Scene scene;
        uint8_t result;
    } body;
} Packet;
_Static_assert(sizeof(Offer)==9 && sizeof(Side)==17 && sizeof(Start)==183 &&
               sizeof(Choices)==14 && sizeof(Scene)==5 && sizeof(Packet)==184 &&
               sizeof(Packet)<=LAB_LINK_MAX,
               "Lab wire layout");

static struct {
    uint32_t rng, roll;
    LabSide mine;
    LabCommand fifo[FIFO_SIZE];
    unsigned head, count;
    uint8_t sent, received;
    uint32_t played;
    unsigned waiting;
    uint8_t announced, ready[2];
    int starting, disconnected, finishing, peer_done, peer_result, confirmed;
} net;

static Word word(uint16_t n) { return (Word){(uint8_t)n,(uint8_t)(n>>8)}; }
static Dword dword(uint32_t n) { return (Dword){word((uint16_t)n),word((uint16_t)(n>>16))}; }
static uint16_t read_word(Word w) { return (uint16_t)(w.lo | w.hi<<8); }
static uint32_t read_dword(Dword d) { return read_word(d.lo) | (uint32_t)read_word(d.hi)<<16; }

static int send_packet(uint8_t type, const void *body, unsigned length)
{
    Packet p;
    p.type=type;
    if (length) memcpy(&p.body,body,length);
    return lab_link_send(&p,1+length);
}

void lab_cancel(void)
{
    lab_link_close();
    S=(LabSession){0};
    lab_match=(LabMatch){0};
    memset(&net,0,sizeof net);
}

static void fail(const char *why)
{
    lab_link_close();
    net.disconnected=1;
    net.finishing=0;
    S.error=why;
    /* The native process must unwind and restore the save before the menu. */
    if (S.phase!=LS_HOST) S.phase=LS_ERROR;
}

void lab_sync_error(void) { fail("BATTLES OUT OF SYNC"); }
int lab_disconnected(void) { return net.disconnected; }
int lab_result_pending(void) { return net.finishing!=0; }

/* Both views read the same server commands. Only synchronize visible
 * transitions. In particular, HP bookkeeping precedes the actual gauge
 * animation, and a background music change (0x55) needs no new wait.
 * 0x80..0x82 are the opening, action menu and send-out after its message. */
static int timed_scene(unsigned code)
{
    switch (code) {
    case 0x30: case 0x32: case 0x33: case 0x34: case 0x36: /* move and damage */
    case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: /* faint and switch */
    case 0x3f: case 0x40: case 0x41: case 0x42: case 0x43: /* weather and gauges */
    case 0x49: case 0x4a: case 0x4c: case 0x4d: /* abilities and effects */
    case 0x51: case 0x52: case 0x53: case 0x54: /* transform and hits */
    case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: /* battle text */
    case 0x80: case 0x81: case 0x82:
        return 1;
    default:
        return 0;
    }
}

/* A short handler can finish on the peer before our next poll. Its next
 * announcement can therefore arrive in the same batch as the current one.
 * An ordered peer cannot proceed further without our next announcement. */
static void receive_scene(const Scene *scene)
{
    unsigned next=net.ready[0]!=0;
    if (!timed_scene(scene->code) || net.ready[next] ||
        read_dword(scene->index)!=net.played+1+next ||
        (next && !net.announced) ||
        (!next && net.announced && net.announced!=scene->code)) {
        lab_sync_error();
        return;
    }
    net.ready[next]=scene->code;
}

int lab_scene_ready(unsigned code)
{
    if (!lab_match.local || S.phase!=LS_HOST || net.disconnected || !timed_scene(code))
        return 1;
    if ((net.ready[0] && net.ready[0]!=code) || (net.announced && net.announced!=code) ||
        (net.peer_done && !net.ready[0]) || ++net.waiting>1200) {
        /* Also handle a peer whose radio is alive but battle has stalled.
         * This watchdog never runs while a human is choosing an action. */
        lab_sync_error();
        return 1;
    }
    if (!net.announced) {
        Scene scene={dword(net.played+1),code};
        if (send_packet(SCENE,&scene,sizeof scene)) net.announced=code;
        /* Give the radio one update to deliver our signal even if the
         * other view is already waiting. Keep audio and rendering live. */
        return 0;
    }
    if (!net.ready[0]) return 0;
    net.ready[0]=net.ready[1];
    net.ready[1]=net.announced=0;
    net.waiting=0;
    ++net.played;
    return 1;
}

int lab_room_id(void)
{
    static const int effect[]={0,1,6,7}; /* ov093 hand_waza_types.h */
    return lab_ai_active() && lab_match.room<4 ? effect[lab_match.room] : 0;
}

static int valid_offer(const Offer *o)
{
    LabRules r=o->rules;
    if (r.format>=3 || r.ai>=5 || r.pool>=3 || r.weather>=5 || r.room>=4 || r.fast>1) return 0;
    if (!o->quick) return !o->size && !o->level;
    return o->quick==1 && o->size>=1+!!r.format && o->size<=6 &&
           o->level>=5 && o->level<=100 && !(o->level%5);
}

static void set_rules(LabRules r)
{
    S.rules=r;
    lab_match.format=r.format;
    lab_match.ai=r.ai;
    lab_match.weather=r.weather;
    lab_match.room=r.room;
    lab_match.fast=r.fast;
}

static LabSide quick_side(void)
{
    return (LabSide){0,S.quick_size,S.quick_level,1,1,{0}};
}

static Side pack_side(LabSide s)
{
    Side wire={s.mode,s.size,s.level,s.items,s.varied,{{0}}};
    if (s.mode==1 && s.size<=6)
        for (unsigned i=0;i<s.size;++i) wire.picks[i]=word(s.picks[i]);
    return wire;
}

static int unpack_side(LabSide *s, const Side *wire)
{
    if (wire->mode>1 || wire->size>6) return 0;
    *s=(LabSide){wire->mode,wire->size,wire->level,wire->items,wire->varied,{0}};
    if (s->mode)
        for (unsigned i=0;i<s->size;++i) s->picks[i]=read_word(wire->picks[i]);
    Side canonical=pack_side(S.quick ? quick_side() : *s);
    return !memcmp(&canonical,wire,sizeof canonical);
}

static int resolve(unsigned side, LabSide s)
{
    if (s.mode==2 && !side && !lab_match.local) {
        int count=lab_party_count();
        if (count<1+!!S.rules.format) {
            fail(count ? "NEED TWO ABLE PARTY MEMBERS" : "NO USABLE PARTY IN SAVE");
            return 0;
        }
        lab_match.party=1;
        lab_match.count[0]=count;
        return 1;
    }
    int n=lab_resolve(lab_match.team[side],&s,S.rules.pool,S.rules.format!=0,&net.rng);
    if (!n) {
        fail("CHECK TEAM SETTINGS");
        return 0;
    }
    lab_match.count[side]=n;
    return 1;
}

static int roll_teams(LabSide other)
{
    /* Rank Quick teams at the shared advertised level, then apply the
     * CPU level preference in solo play. A given Quick roll always gives
     * the player the same roster on a host or a single console. */
    const LabSide sides[2]={net.mine,S.quick ? quick_side() : other};
    net.roll=net.rng=lab_team_seed(sides,S.rules.pool,S.rules.format!=0,
                                   S.rules.weather,S.rules.room,net.roll);
    if (!resolve(0,net.mine) || !resolve(1,other)) return 0;
    lab_match.seed=net.rng;
    return 1;
}

static Start pack_start(LabSide host)
{
    Start start={.roll=dword(net.roll),.seed=dword(lab_match.seed),.host=pack_side(host)};
    for (unsigned i=0;i<2;++i) {
        start.count[i]=lab_match.count[i];
        for (unsigned j=0;j<start.count[i];++j) {
            const LabMon *m=&lab_match.team[i][j];
            Recipe *r=&start.team[i][j];
            r->species=word(m->species);
            r->level=m->level;
            r->item=word(m->item);
            for (unsigned k=0;k<4;++k) r->moves[k]=word(m->moves[k]);
        }
    }
    return start;
}

static void verify_start(const Start *start)
{
    /* Rebuild the whole packet from the catalog and the visitor's actual
     * selections. Never index a table or size a loop with transmitted
     * recipe fields. This verifies every species, move, item, count and seed. */
    LabSide host;
    if (!unpack_side(&host,&start->host)) { fail("INVALID HOST TEAM"); return; }
    net.rng=net.roll=read_dword(start->roll);
    if (!resolve(0,host) || !resolve(1,net.mine)) return;
    lab_match.seed=net.rng;
    Start expected=pack_start(host);
    if (memcmp(start,&expected,sizeof expected)) { fail("TEAMS DO NOT MATCH"); return; }
    S.phase=LS_LAUNCH;
}

void lab_begin(unsigned mode,const LabRules *rules,const LabSide sides[2],
               unsigned quick,uint32_t seed)
{
    lab_cancel();
    net.rng=seed;
    lab_match.local=mode!=LAB_SOLO;
    lab_match.guest=mode==LAB_JOIN;
    S.quick=quick!=0;
    if (!lab_match.guest) {
        LabRules r=*rules;
        if (quick && r.format!=2) r.format=lab_random(&net.rng,2);
        if (r.weather==5) r.weather=1+lab_random(&net.rng,4);
        if (r.room==4) r.room=1+lab_random(&net.rng,3);
        if (quick) {
            S.quick_size=1+lab_random(&net.rng,6);
            if (r.format && S.quick_size==1) S.quick_size=2;
            S.quick_level=sides[0].level;
        }
        Offer offer={r,S.quick,S.quick_size,S.quick_level};
        if (!valid_offer(&offer)) { fail("CHECK BATTLE RULES"); return; }
        set_rules(r);
        net.roll=net.rng;
        net.mine=quick ? quick_side() : sides[0];
        if (!lab_match.local) {
            LabSide other=sides[1];
            if (quick) {
                other=quick_side();
                other.level=sides[1].level;
            }
            if (!roll_teams(other)) return;
            S.phase=LS_LAUNCH;
            return;
        }
        if (!resolve(0,net.mine)) return; /* Validate before advertising. */
    }
    S.phase=LS_SEARCH;
    lab_link_start(!lab_match.guest);
}

void lab_accept(const LabSide *team)
{
    if (S.phase!=LS_INVITE) return;
    net.mine=S.quick ? quick_side() : *team;
    if (net.mine.mode==2) net.mine.mode=0;
    Side wire=pack_side(net.mine);
    if (send_packet(TEAM,&wire,sizeof wire)) S.phase=LS_WAIT;
}

static int valid_command(const LabCommand *cmd)
{
    if (!cmd->count || cmd->count>2 || cmd->replace>1) return 0;
    for (unsigned i=0;i<cmd->count;++i) {
        LabReply a=cmd->actions[i];
        if (a.kind>4 || a.index>5 || a.target>7) return 0;
    }
    return 1;
}

int lab_send_command(const LabCommand *cmd)
{
    if (!lab_match.local || S.phase!=LS_HOST || net.disconnected) return -1;
    if (!valid_command(cmd) || net.peer_done) { lab_sync_error(); return -1; }
    Choices wire={.sequence=net.sent,.turn=cmd->turn,.count=cmd->count,
                  .replace=cmd->replace,.check=dword(cmd->check)};
    for (unsigned i=0;i<cmd->count;++i) wire.actions[i]=cmd->actions[i];
    if (!send_packet(CHOICES,&wire,sizeof wire)) return 0;
    ++net.sent;
    return 1;
}

int lab_recv_command(LabCommand *cmd)
{
    if (!lab_match.local || S.phase!=LS_HOST || net.disconnected) return -1;
    if (!net.count) {
        if (net.peer_done) { lab_sync_error(); return -1; }
        return 0;
    }
    *cmd=net.fifo[net.head];
    net.head=(net.head+1)%FIFO_SIZE;
    --net.count;
    return 1;
}

static void enqueue_command(const Choices *wire)
{
    LabCommand cmd={.turn=wire->turn,.count=wire->count,.replace=wire->replace,
                    .check=read_dword(wire->check)};
    memcpy(cmd.actions,wire->actions,sizeof cmd.actions);
    if (wire->sequence!=net.received || !valid_command(&cmd)) {
        lab_sync_error();
        return;
    }
    net.fifo[(net.head+net.count)%FIFO_SIZE]=cmd;
    ++net.count;
    ++net.received;
}

void lab_battle_done(int outcome)
{
    if (net.disconnected) { S.phase=LS_ERROR; return; }
    S.outcome=outcome;
    S.phase=LS_DONE;
    if (!lab_match.local) return;
    if ((unsigned)outcome>4) { fail("BATTLE COULD NOT FINISH"); return; }
    if (net.count || net.ready[0] || net.announced) { lab_sync_error(); return; }
    net.finishing=1;
}

static void receive(const Packet *p, unsigned n)
{
    if (lab_match.guest && S.phase==LS_SEARCH && p->type==OFFER && n==1+sizeof(Offer) &&
        valid_offer(&p->body.offer)) {
        const Offer *o=&p->body.offer;
        set_rules(o->rules);
        S.quick=o->quick;
        S.quick_size=o->size;
        S.quick_level=o->level;
        S.phase=LS_INVITE;
        return;
    }
    if (S.phase==LS_WAIT) {
        if (!lab_match.guest && !net.starting && p->type==TEAM && n==1+sizeof(Side)) {
            LabSide visitor;
            if (!unpack_side(&visitor,&p->body.side)) { fail("INVALID VISITING TEAM"); return; }
            if (!roll_teams(visitor)) return;
            net.starting=1;
            return;
        }
        if (lab_match.guest && p->type==START && n==1+sizeof(Start)) {
            verify_start(&p->body.start);
            return;
        }
    }
    if ((S.phase==LS_LAUNCH || S.phase==LS_HOST) && !net.peer_done && p->type==SCENE) {
        if (n!=1+sizeof(Scene)) lab_sync_error();
        else receive_scene(&p->body.scene);
        return;
    }
    if ((S.phase==LS_LAUNCH || S.phase==LS_HOST) && !net.peer_done &&
        p->type==CHOICES && n==1+sizeof(Choices)) {
        enqueue_command(&p->body.choices);
        return;
    }
    if (S.phase==LS_LAUNCH || S.phase==LS_HOST || S.phase==LS_DONE) {
        if (p->type==RESULT && n==2 && !net.peer_done && p->body.result<=4) {
            net.peer_done=1;
            net.peer_result=p->body.result;
            return;
        }
        if (p->type==CONFIRM && n==1 && net.peer_done && net.finishing>=2) {
            net.confirmed=1;
            return;
        }
    }
    fail("INCOMPATIBLE BATTLE DATA");
}

static void finish(int state)
{
    /* Native result values are local. Wait for the other animation and
     * acknowledgements before either console tears down the UDS network. */
    static const uint8_t opposite[]={1,0,2,4,3};
    if (net.peer_done && net.peer_result!=opposite[S.outcome]) {
        lab_sync_error();
        return;
    }
    uint8_t result=S.outcome;
    if (net.finishing==1 && send_packet(RESULT,&result,1)) net.finishing=2;
    if (net.finishing==2 && net.peer_done && send_packet(CONFIRM,NULL,0)) net.finishing=3;
    if (net.finishing==3 && net.confirmed &&
        (state==LAB_LINK_ERROR || lab_link_idle())) {
        net.finishing=0;
        lab_link_close();
    }
}

void lab_session_poll(void)
{
    if (!lab_match.local || S.phase==LS_ERROR || net.disconnected ||
        (S.phase==LS_DONE && !net.finishing)) return;
    int state=lab_link_poll();
    if (S.phase==LS_SEARCH && !lab_match.guest && state==LAB_LINK_CONNECTED) {
        Offer o={S.rules,S.quick,S.quick_size,S.quick_level};
        if (send_packet(OFFER,&o,sizeof o)) S.phase=LS_WAIT;
    }
    /* Hold back the transport when the other battle runs ahead. The radio
     * continues acknowledging and retaining ordered messages independently. */
    Packet p;
    unsigned n;
    while (net.count<FIFO_SIZE && (n=lab_link_recv(&p,sizeof p))) {
        receive(&p,n);
        if (net.disconnected) return;
    }
    if (net.starting) {
        Start start=pack_start(net.mine);
        if (send_packet(START,&start,sizeof start)) {
            net.starting=0;
            S.phase=LS_LAUNCH;
        }
    }
    if (S.phase==LS_DONE) {
        finish(state);
        if (!net.finishing) return;
    }
    if (state==LAB_LINK_ERROR) fail(lab_link_error());
}
