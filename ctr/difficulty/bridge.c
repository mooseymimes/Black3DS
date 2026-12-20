/* Local ARM11 battle adapter. Use the port's real structures, legal move
 * mask and action setters. No DS pointers, patched binaries or save edits. */
#include <stdio.h>
#include <string.h>
#include "ov093.h"
#include "ov093/btl_main.h"
#include "ov093/btl_client.h"
#include "ov093/btlv_core.h"
#include "ov093/btl_pokeparam.h"
#include "ov093/btl_sickcont.h"
#include "ov093/btl_server_flow.h"
#include "ov093/btl_action_word.h"
#include "ov093/btl_field.h"
#include "arm9/gf_standard.h"
#include "arm9/poke_tool.h"
#include "arm9/mystatus.h"
#include "arm9/strbuf.h"
#include "telemetry.h"
#include "ai.h"
#include "strategy.h"
#include "plan.h"

extern unsigned ctr_difficulty;
extern unsigned ctr_party_exp;
extern int bw_slots_current(void);
#ifdef CTR_LAB
extern int lab_is_local(void);
extern int lab_ai_active(void);
#endif
extern const AiMoveData g_host_moves[];
extern const int g_host_move_count;

const AiMoveData *ai_move(u16 id)
{
    return &g_host_moves[id < g_host_move_count ? id : 0];
}

typedef struct BtlMain MainModule;
typedef struct BtlSide PokeCon;
typedef struct BtlSideSlot BattleParty;
typedef struct BtlPokeParam BattleMon;
typedef struct BtlServerFlow ServerFlow;
typedef BtlClient Client;
#define CL_ID(c) ((c)->clientId)
#define CL_MM(c) ((c)->main)
#define CL_POKECON(c) ((c)->side)
#define CL_PARTY(c) ((c)->sideData)
#define PokeCon_GetFrontMon BTL_SIDE_GetPokeAtPosThunk
#include "battle_view.inc"
#include "observations.inc"

int ctr_team_exp_enabled(void)
{
#ifdef CTR_LAB
    if (lab_ai_active()) return 0;
#endif
    return ctr_party_exp == 1;
}

/* The battle view owns this buffer. Use the usual printer and wait state. */
void ctr_exp_summary(struct BtlvCore *view, u32 count, u32 total)
{
    char line[64];
    u16 text[sizeof line];
    snprintf(line, sizeof line, "%lu Pok\xe9mon gained\n%lu EXP in total!",
             (unsigned long)count, (unsigned long)total);
    unsigned i = 0;
    for (; line[i]; ++i)
        text[i] = line[i] == '\n' ? 0xfffe : (u8)line[i];
    text[i] = 0xffff;
    STRBUF_SetString(view->msgBuffer, text);
    BTLV_CORE_PrintMessageBuffer(view);
}

static void observe_foe(AiMon *m, BattleMon *raw)
{
    if (!raw) return;
    int mask = BTL_POKEPARAM_IsIllusionActive(raw);
    struct PokemonParam *display = mask ? BTL_POKEPARAM_GetDisplayMon(raw) : 0;
    unsigned species = display ? POKE_TOOL_GetPartyValue(display,5,0) : m->species;
    unsigned form = display ? POKE_TOOL_GetPartyValue(display,0x6f,0) : (unsigned)Mon_Get(raw,0x13);
    estimate_foe(m,species,form,mask);
}

static u8 switch_in[2];
static Client *human_partner;

/* Only the Lab's local CPU partner is offered the lead's committed plan. */
void ctr_ai_partner_plan(Client *c)
{
    human_partner = c;
}

static void partner_action(AiView *v, Client *c, u8 side)
{
    if (!v->ally.present) return;
    if (human_partner == c && c->slotIndex == 1) {
        BattleMon *lead = BTL_SLOT_GetPoke(c->sideData,0);
        union BtlAction *a = c->actions;
        if (!lead || BTL_CLIENT_IsActionForced(c,lead,NULL)) return;
        AiPlan p = {.valid=1, .poke_id=v->ally.poke_id};
        if (BTL_ACTION_GetKind(a) == 1) {
            p.move = BTL_ACTION_GetFightMove(a);
            p.target_pos = a->fight.targetPos;
            if (!p.move || p.move >= g_host_move_count) return;
            ai_partner_plan(v,&p);
        } else if (BTL_ACTION_GetKind(a) == 3) {
            p.kind = AI_ACT_SWITCH;
            switch_in[side] = a->change.memberIndex;
        } else return;
        v->plan = p;
    } else if (s_plan[side].valid && s_plan_turn[side] == v->turn &&
               s_plan[side].poke_id == v->ally.poke_id) {
        v->plan = s_plan[side];
    }
    if (v->plan.valid && v->plan.kind == AI_ACT_SWITCH &&
        switch_in[side] < v->party_count && c->slotCount == 2) {
        v->ally = v->party[switch_in[side]];
        v->ally.active = 0;
    }
}

/* Only bounded aggregate tendencies may survive a battle. */
void ctr_battle_reset(void)
{
    ai_habits_reset(&s_hab);
    profile = -1;
    human_partner = NULL;
    memset(revealed,0,sizeof revealed);
    __builtin_memset(s_have_switched, 0, sizeof s_have_switched);
    __builtin_memset(s_plan, 0, sizeof s_plan);
    s_sf = 0;
    s_sim_n = 0;
}

enum { ORIGINAL, SINGLE, DOUBLE, WILD };

static int battle_mode(Client *c)
{
#ifdef CTR_LAB
    /* The Lab uses non-story facility rules and can also request a move
     * for the player's partner. Neither is a story trainer client. */
    if (lab_ai_active() && ctr_difficulty && ctr_difficulty <= 3 &&
        c->main && c->side && c->sideData && !c->isComm)
        return BTL_MAIN_GetRule(c->main) ? DOUBLE : SINGLE;
#endif
    if (!ctr_difficulty || ctr_difficulty > 3 || c->kind != 1 || c->isComm ||
        !c->recorder || !c->sideData || !c->main || !c->side) return ORIGINAL;
    unsigned rule = BTL_MAIN_GetRule(c->main);
    if (rule > 1) return ORIGINAL;
    unsigned opp = BTL_MAIN_GetCompetitor(c->main);
    if (opp == 1) return rule ? DOUBLE : SINGLE;
    /* Preserve roamers' escape script, demo battles and the catching lesson. */
    if (opp == 0 && ctr_difficulty >= 2 && !BTL_MAIN_CheckSetupStatusFlag(c->main,8))
        return WILD;
    return ORIGINAL;
}

int ctr_battle_switching(Client *c)
{
    int mode = battle_mode(c);
    return mode == SINGLE || (mode == DOUBLE && ctr_difficulty >= 2);
}

static int wild_choice(AiView *v, AiDecision *d, BattleMon *me, BattleMon *foes[2])
{
    struct PokemonParam *p = BTL_POKEPARAM_GetMon(me);
    if (!p) return 0;
    int start = POKE_TOOL_GetPartyValue(p, 0, 0) % 6, best = -1, stat = 0;
    v->nature = POKE_TOOL_GetPartyValue(p, 0x70, 0) % 25;
    for (int i = 0; i < 6; ++i) {
        int k = (start+i)%6, iv = POKE_TOOL_GetPartyValue(p, 0x46+k, 0)&31;
        if (iv > best) { best = iv; stat = k; }
    }
    v->trait = stat*5 + best%5;
    v->wild = 1;
    v->grudge_pos = 0xff;
    if (foes[1]) {
        for (int i=0; i<2; ++i) {
            if (BTL_POKEPARAM_GetLastMoveSlot(foes[i]) == v->self_pos &&
                ai_move(Mon_GetPrevMove(foes[i]))->power)
                v->grudge_pos = i ? v->foe2_pos : v->foe_pos;
        }
    }
    ai_choose_wild(v, d);
    return 1;
}

/* Return zero to fall through to TR_AI_Start with its original inputs. */
int ctr_battle_choose(Client *c, const u8 *legal)
{
    int mode = battle_mode(c);
    if (!mode) return 0;
    MainModule *mm = c->main;
    PokeCon *pc = c->side;
    BattleMon *me = c->activeMon, *foes[2] = {0};
    int dbl = BTL_MAIN_GetRule(mm) == 1;
    u8 pos = Main_PokeIDToPos(mm,pc,Mon_GetPokeID(me)), side = pos&1;
    if (pos >= (dbl ? 4 : 2) || !BTL_MAIN_GetServerFlow(mm)) return 0;
    u8 fp[2] = {0}, n = 0;
    for (u8 i=0; i<(dbl ? 2 : 1); ++i) {
        u8 p = (side^1) + 2*i;
        BattleMon *m = live_front(pc,p);
        if (m) { fp[n] = p; foes[n++] = m; }
    }
    if (!n) return 0;
    AiView v;
    AiDecision d = {0};
    build_view(&v, c, me, foes[0]);
    observe_foe(&v.foe,foes[0]);
    v.self_pos = pos;
    v.foe_pos = fp[0];
    if (dbl) {
        v.ally_pos = pos^2;
        v.foe_bench = bench_behind(mm,pc,fp[0]);
        if (foes[1]) {
            fill_mon(&v.foe2,foes[1]);
            observe_foe(&v.foe2,foes[1]);
            v.foe2_pos = fp[1];
            v.foe2_bench = bench_behind(mm,pc,fp[1]);
        }
        BattleMon *ally = live_front(pc,v.ally_pos);
        if (ally) {
            fill_friend(&v.ally,ally);
            v.ally.active = 1;
            u8 allowed[4];
            BTL_CLIENT_BuildUsableMoveMask(c,ally,allowed);
            for (int i=0; i<4; ++i) if (!allowed[i]) v.ally.pp[i]=0;
        }
        if (mode == DOUBLE) partner_action(&v,c,side);
        human_partner = NULL;
    }
    for (int i=0; i<4; ++i)
        if (!legal[i]) v.self.pp[i] = 0;
    if (ctr_battle_switching(c) && Party_CountAlive(c->sideData)>c->slotCount) {
        u8 blocker;
        u16 ability;
        u8 slots[AI_MAX_PARTY], mask=0;
        unsigned count=BTL_CLIENT_ListAbleMons(c,slots);
        for (unsigned i=0; i<count; ++i)
            if (slots[i]<v.party_count && !BTL_CLIENT_HasSlotInOrder(c,slots[i]) &&
                !(v.plan.valid && v.plan.kind==AI_ACT_SWITCH && c->slotCount==2 &&
                  switch_in[side]==slots[i])) mask |= 1u<<slots[i];
        for (int i=0; i<v.party_count; ++i)
            if (i!=v.self_slot && !(mask & (1u<<i))) v.party[i].present=0;
        v.can_switch = mask && BTL_CLIENT_GetEscapeBlocker(c,me,&blocker,&ability)==4;
    }
    if (mode == WILD) {
        if (!wild_choice(&v,&d,me,foes)) return 0;
    } else {
        int learn = side;
#ifdef CTR_LAB
        if (lab_is_local()) learn = 0;
#endif
        if (learn) {
            if (profile < 0) {
#ifdef CTR_LAB
                if (lab_ai_active()) load_profile(0,0);
                else
#endif
                {
                    struct MyStatus *trainer = BTL_MAIN_GetPlayerStatus(mm);
                    int slot = bw_slots_current();
                    if (trainer && slot>0) load_profile(slot,MYSTATUS_GetId(trainer));
                }
            }
            ai_habits_observe(&s_hab,&v);
            v.habits = &s_hab;
        }
        ai_choose_action(&v,&d);
        if (learn) ai_habits_note(&s_hab,&v,&d);
    }
    if (d.kind == AI_ACT_SWITCH && v.can_switch &&
        d.switch_slot < v.party_count && d.switch_slot != v.self_slot &&
        v.party[d.switch_slot].present && v.party[d.switch_slot].hp &&
        !BTL_CLIENT_HasSlotInOrder(c,d.switch_slot)) {
        BTL_CLIENT_SetSlotOrder(c,c->slotIndex,d.switch_slot);
        BTL_ACTION_SetChange(c->actionCursor,c->slotIndex,d.switch_slot);
        if (dbl) {
            s_plan[side] = d.plan;
            s_plan_turn[side] = v.turn;
            switch_in[side] = d.switch_slot;
        }
        s_last_switch_turn[c->clientId&3] = v.turn;
        s_have_switched[c->clientId&3] = 1;
        ctr_event("AI switch",ctr_difficulty,v.turn);
        return 1;
    }
    if (d.move_slot >= 4 || !legal[d.move_slot] || !v.self.moves[d.move_slot]) {
        ctr_event("AI fallback",ctr_difficulty,v.turn);
        return 0;
    }
    if (mode == DOUBLE) {
        s_plan[side] = d.plan;
        s_plan_turn[side] = v.turn;
    }
    u8 target = d.target_pos;
    if (target != fp[0] && !(foes[1] && target == fp[1]) && target != pos &&
        !(v.ally.present && target == v.ally_pos)) target = fp[0];
    BTL_ACTION_SetFight(c->actionCursor,v.self.moves[d.move_slot],target);
    ctr_event(mode == WILD ? "AI wild" : dbl ? "AI double" : "AI single",
              ctr_difficulty,v.turn);
    return 1;
}

int ctr_battle_order(Client *c, u8 *list, unsigned count, BattleMon *opponent)
{
    int mode=battle_mode(c);
    if (count < 2 || count > AI_MAX_PARTY || (mode!=SINGLE && mode!=DOUBLE) ||
        !BTL_MAIN_GetServerFlow(c->main)) return 0;
    AiView v;
    int score[AI_MAX_PARTY];
    build_view(&v,c,0,opponent);
    observe_foe(&v.foe,opponent);
    if (profile >= 0) v.habits = &s_hab;
    for (unsigned i=0; i<count; ++i) {
        if (list[i] >= v.party_count) return 0;
        score[i] = ai_replacement_score(&v,list[i]);
    }
    if (mode==DOUBLE && v.foe_pos<4) {
        BattleMon *other=live_front(c->side,v.foe_pos^2);
        if (other) {
            v.foe=(AiMon){0};
            fill_mon(&v.foe,other);
            observe_foe(&v.foe,other);
            v.foe_pos^=2;
            for (unsigned i=0; i<count; ++i) {
                int second=ai_replacement_score(&v,list[i]);
                int worst=second<score[i] ? second : score[i];
                score[i]+=second+worst;
            }
        }
    }
    for (unsigned i=1; i<count; ++i) {
        u8 slot = list[i];
        int value = score[i];
        unsigned j = i;
        while (j && score[j-1]<value) {
            score[j]=score[j-1];
            list[j]=list[j-1];
            --j;
        }
        score[j]=value;
        list[j]=slot;
    }
    ctr_event("AI replacement",ctr_difficulty,v.turn);
    return 1;
}
