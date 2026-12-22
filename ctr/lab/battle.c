/* The Lab owns a short-lived native process. It does not create a field,
 * run field battle-result scripts or enter Black's DS multiplayer stack. */
#include <stdlib.h>
#include <string.h>
#include "ov093.h"
#include "ov096.h"
#include "ov093/btl_main.h"
#include "ov093/btl_client.h"
#include "ov093/btl_pokeparam.h"
#include "ov093/btl_server_flow.h"
#include "ov093/btl_calc.h"
#include "ov093/btl_action_word.h"
#include "ov096/tr_ai.h"
#include "arm9/procsys.h"
#include "arm9/btl_setup_types.h"
#include "arm9/btl_setup.h"
#include "arm9/game_data.h"
#include "arm9/gfl_heap.h"
#include "arm9/gfl_heap_wrap.h"
#include "arm9/gfl_use.h"
#include "arm9/comm_player_support.h"
#include "arm9/poke_tool.h"
#include "arm9/pokeparty.h"
#include "arm9/mystatus.h"
#include "arm9/strbuf.h"
#include "arm9/waza_tool.h"
#include "arm9/save_control.h"
#include "arm9/zonedata.h"
#include "telemetry.h"
#include "battle.h"
#include "lab.h"

extern unsigned ctr_difficulty;
extern int ctr_battle_choose(BtlClient *, const u8 *);
extern void ctr_ai_partner_plan(BtlClient *);
extern const ProcData *bw_dsref_ov088_d_021BD66C;

enum { PLAYER, OPPONENT };
enum { LAB_SINGLES, LAB_DOUBLES, LAB_PARTNER };
enum { EASY, ORIGINAL, SMART, HARD, EXPERT };
enum { LAB_HEAP = 4, STRUGGLE = 165 };
static struct {
    struct GameData *game;
    struct BattleSetupParam *setup;
    void *save, *backup;
    u32 bytes;
    unsigned difficulty;
    int active, thinking;
} match;

extern struct BtlCalcWork gBtlCalcWork;

int lab_ai_active(void) { return match.active; }
int lab_fast_active(void) { return match.active && lab_match.fast; }
int lab_is_local(void) { return match.active && lab_match.local; }
int lab_is_guest(void) { return lab_is_local() && lab_match.guest; }

void lab_battle_seed(BtlRngState *rng)
{
    if (lab_is_local()) {
        uint32_t seed = lab_match.seed;
        lab_random(&seed, 1);
        rng->seed = ((u64)seed << 32) | lab_match.seed;
    }
}

/* A soft reset tears down the entire DS heap before any Proc exit runs.
 * Discard host-owned state only. The game reloads the save from disk. */
void lab_battle_reset(void)
{
    extern void lab_menu_reset(void);
    if (match.active) ctr_difficulty = match.difficulty;
    free(match.backup);
    memset(&match, 0, sizeof match);
    lab_menu_reset();
}

int lab_party_count(void)
{
    struct SaveControl *save = SAVE_CONTROL_Get();
    if (!save || !SAVE_CONTROL_HasFlashSave(save)) return 0;
    struct Party *party = POKEPARTY_GetSaveData(save);
    if (!party || POKEPARTY_GetCount(party) > 6) return 0;
    return (int)POKEPARTY_GetBattleReadyCount(party);
}

static int add_team(unsigned side)
{
    struct Party *party = match.setup->party[side ^ lab_match.guest];
    if (!side && lab_match.party)
        return !lab_match.local && lab_party_count() > (lab_match.format != 0);

    unsigned count = lab_match.count[side];
    if (count <= (lab_match.format != 0) || count > 6) return 0;
    POKEPARTY_Init(party);
    /* Keep the chosen moves/items even on Hard. Upgrade the CPU's IVs.
     * Two humans receive identical IVs regardless of partner difficulty. */
    unsigned iv = lab_match.local ? 31 : side == PLAYER ? 15 :
                  lab_match.ai >= HARD ? 31 : lab_match.ai == EASY ? 0 : 15;
    /* Save IDs and the system RNG differ between consoles. Generate the
     * same trainer, ability, gender and nature for each rental on both. */
    uint32_t seed = lab_match.seed ^ (side ? 0xd1b54a35u : 0x9e3779b9u);
    u32 owner = lab_match.local ? seed : MYSTATUS_GetId(GAME_DATA_GetMyStatus(match.game)) ^ side;
    for (unsigned i = 0; i < count; ++i) {
        const LabMon *entry = &lab_match.team[side][i];
        if (!entry->species || entry->species > LAB_SPECIES ||
            !entry->level || entry->level > 100 || entry->item >= 627 ||
            !entry->moves[0]) return 0;
        for (unsigned j = 0; j < 4; ++j)
            if (entry->moves[j] >= 560 || (j && entry->moves[j] && !entry->moves[j-1]))
                return 0;

        lab_random(&seed, 1);
        struct PokemonParam *mon = POKE_TOOL_CreateEx(entry->species, entry->level,
            owner, iv * 0x2108421u, lab_match.local ? seed : 0xffffffff00000000ULL, LAB_HEAP);
        if (!mon) return 0;
        if (lab_match.local) POKE_TOOL_SetNature(mon, lab_random(&seed, 25));
        for (unsigned j = 0; j < 4; ++j)
            POKE_TOOL_SetMoveSlot(mon, entry->moves[j], j);
        POKE_TOOL_SetPartyValue(mon, 6, entry->item);
        POKE_TOOL_SetPartyValue(mon, 9, 255);
        int added = POKEPARTY_Add(party, mon);
        GFL_HEAP_Free(mon);
        if (!added) return 0;
    }
    return 1;
}

static int prepare(void)
{
    static const u8 weather[] = {0, BTL_WEATHER_RAIN, BTL_WEATHER_SUN,
                                  BTL_WEATHER_SAND, BTL_WEATHER_HAIL};
    static const u16 player[] = {'P','l','a','y','e','r',0xffff};
    static const u16 host[] = {'H','o','s','t',0xffff};
    static const u16 guest[] = {'G','u','e','s','t',0xffff};
    static const u16 cpu[] = {'L','a','b',0xffff};
    if (lab_match.guest > lab_match.local || lab_match.format > LAB_PARTNER ||
        lab_match.ai > EXPERT || lab_match.weather >= sizeof weather) return 0;

    /* The facility rules suppress Exp, caught/seen flags and money. Native
     * code still increments record counters, so preserve the complete save
     * work area, including when there is no Continue file yet. */
    match.save = SAVE_CONTROL_GetWorkArea(SAVE_CONTROL_Get(), &match.bytes);
    if (!match.save || !match.bytes || !(match.backup = malloc(match.bytes))) return 0;
    memcpy(match.backup, match.save, match.bytes);
    GFL_HEAP_CreateChildHeap(1, 3, 0xa000);
    GFL_HEAP_CreateChildHeap(1, LAB_HEAP, 0x10000);
    match.game = GAME_DATA_Create(3);
    ZONEDATA_Init(3); /* battle lighting uses the zone tables */
    struct MyStatus *profile = GAME_DATA_GetMyStatus(match.game);
    if (MYSTATUS_IsNameEmpty(profile)) MYSTATUS_CopyName(profile->name, player);
    COMM_PLAYER_SUPPORT_Init(GAME_DATA_GetPmsWork(match.game));
    struct FieldSituation field;
    BTL_SETUP_InitCommFieldSituation(&field);
    field.weather = weather[lab_match.weather];
    struct BattleSetupParam *setup = match.setup = BTL_SETUP_Create(LAB_HEAP);
    BTL_SETUP_SetupTrainerBase(setup, match.game, lab_match.format != LAB_SINGLES, &field, LAB_HEAP);
    BTL_SETUP_SetTrainer(setup, match.game, OPPONENT, &setup->party[OPPONENT], 0, LAB_HEAP);
    struct BattleTrainerData *tr = setup->trainerData[OPPONENT];
    tr->trainerType = 49;  /* Hard's Ace Trainer */
    tr->aiFlags = 7 | (lab_match.format ? 0x80 : 0);
    STRBUF_SetString(tr->name, lab_match.guest ? host : lab_match.local ? guest : cpu);
    if (!add_team(PLAYER) || !add_team(OPPONENT)) return 0;
    BTL_SETUP_ChangeToSubway(setup);
    setup->netId = lab_match.guest;
    setup->badgeCount = 8;
    setup->recordEnabled = 0;
    match.difficulty = ctr_difficulty;
    ctr_difficulty = lab_match.ai >= SMART ? lab_match.ai - 1 : 0;
    match.active = 1;
    GFL_USE_CancelChangeAndPlayBgm(setup->bgmBattle, 0xffff);
    ctr_event("Lab battle", lab_match.format, lab_match.ai);
    return 1;
}

/* Use the same native process functions as EVENT_BATTLE_ProcBattleTask.
 * The process manager loads overlay 93 before calling any of them. */
static u32 battle_init(Proc *proc, u32 *step, void *arg, void *work)
{
    return BTL_MAIN_ProcInit((struct ProcHandle *)proc, step, arg, work);
}

static u32 battle_main(Proc *proc, u32 *step, void *arg, void *work)
{
    return BTL_MAIN_ProcMain((struct ProcHandle *)proc, step, arg, work);
}

static u32 battle_end(Proc *proc, u32 *step, void *arg, void *work)
{
    (void)arg;
    return BTL_MAIN_ProcExit((struct ProcHandle *)proc, step, 0, work);
}

static u32 lab_init(Proc *proc, u32 *step, void *arg, void *work)
{
    static const ProcData battle = {battle_init, battle_main, battle_end};
    (void)proc; (void)step; (void)arg; (void)work;
    memset(&match, 0, sizeof match);
    if (prepare()) PROCSYS_PushGlobal(93, &battle, match.setup);
    return 1;
}

static u32 lab_main(Proc *proc, u32 *step, void *arg, void *work)
{
    (void)proc; (void)step; (void)arg; (void)work;
    return 1; /* resumed after the battle child has completed */
}

static u32 lab_end(Proc *proc, u32 *step, void *arg, void *work)
{
    (void)proc; (void)step; (void)arg; (void)work;
    int outcome = BTL_RESULT_COMM_ERROR;
    if (match.active) {
        ctr_difficulty = match.difficulty;
        if (!lab_match.local || !lab_disconnected())
            outcome = match.setup->outcome;
        match.active = 0;
    }
    if (match.setup) BTL_SETUP_Delete(match.setup);
    if (match.game) {
        GAME_DATA_Delete(match.game);
        ZONEDATA_Exit();
    }
    if (match.backup) {
        GFL_HEAP_DeleteChecked(LAB_HEAP);
        GFL_HEAP_DeleteChecked(3);
        memcpy(match.save, match.backup, match.bytes);
        free(match.backup);
    }
    memset(&match, 0, sizeof match);
    ctr_event("Lab result", outcome, 0);
    lab_battle_done(outcome);
    PROCSYS_ReplaceGlobal(88, bw_dsref_ov088_d_021BD66C, 0);
    return 1;
}

void lab_battle_launch(void)
{
    static const ProcData lab = {lab_init, lab_main, lab_end};
    PROCSYS_ReplaceGlobal(~0u, &lab, 0);
}

/* Mirror ov095 BTLV_SCD_BuildTargetSet. The native selector labels
 * single-target moves with ranges 2 (any other), 3 (user or ally),
 * 4 (ally), 1 (foe). Spread, field, self and random targets are automatic. */
static u8 targets(BtlClient *client, u16 move)
{
    if (client->slotCount == 1) return 0;
    unsigned kind = move == 174 ? (unsigned)BTL_CALC_GetCurseTargetKind(client->activeMon) :
                                 WAZA_TOOL_GetParam(move, 0x1b);
    static const int ranges[] = {0x200, 0x300, 0x400, 0x100};
    if (kind >= 4) return 0;
    int pos = BTL_MAIN_GetTrainerSlotOfPoke(client->main, client->side,
                                         BTL_POKEPARAM_GetPokeId(client->activeMon));
    /* Black can retain the previous target after that slot fainted.
     * Validate the move's range here. The server handles retargeting. */
    u8 positions[8], bits = 0;
    int n = BTL_MAIN_DecodeMessageCode(client->main, pos | ranges[kind], positions);
    for (int i = 0; i < n; ++i)
        if (positions[i] < 4) bits |= 1u << positions[i];
    return bits;
}

static u8 reserves(BtlClient *client)
{
    u8 list[6], mask = 0;
    int n = BTL_CLIENT_ListAbleMons(client, list);
    for (int i = 0; i < n; ++i)
        if (!BTL_CLIENT_HasSlotInOrder(client, list[i])) mask |= 1u << list[i];
    return mask;
}

static void automatic_move(BtlClient *client, u16 move)
{
    int target = BTL_CALC_PeekMoveTarget(client->main, client->side, client->activeMon,
                                         move, &client->rngSave);
    BTL_ACTION_SetFight(client->actionCursor, move, target);
}

/* Use Black's VM at Original, including for a CPU ally on the near side.
 * Only opponents have a VM by default. BTL_CLIENT_Delete releases either
 * client's recorder. The VM may request additional ticks on a slow turn. */
static int cpu_action(BtlClient *client)
{
    u8 legal[4], slots[4];
    struct BtlPokeParam *mon = client->activeMon;
    if (BTL_CLIENT_BuildUsableMoveMask(client, mon, legal) == 4) {
        BTL_CLIENT_SetStruggleAction(client->actionCursor, client, mon);
        return 1;
    }
    if (lab_match.ai >= SMART) {
        /* Only the trainer's second slot reaches this branch. Slot zero's
         * action is already in client->actions, including the chosen target.
         * Refresh every decision so backing up cannot leave a stale plan. */
        ctr_ai_partner_plan(client);
        if (ctr_battle_choose(client, legal)) return 1;
    }
    if (lab_match.ai == ORIGINAL) {
        if (!client->recorder)
            client->recorder = TR_AI_Create(client->main, BTL_MAIN_GetServerFlow(client->main),
                                            client->side, 0x87, client->heapId);
        if (!match.thinking) {
            unsigned pos = BTL_MAIN_GetTrainerSlotOfPoke(client->main, client->side,
                                                         BTL_POKEPARAM_GetPokeId(mon));
            TR_AI_Start(client->recorder, legal, pos);
        }
        match.thinking = TR_AI_Think(client->recorder);
        if (match.thinking) return 0;
        unsigned slot = TR_AI_GetChosenMove(client->recorder);
        if (slot < 4 && legal[slot]) {
            BTL_ACTION_SetFight(client->actionCursor, BTL_POKEPARAM_GetMoveId(mon, slot),
                                TR_AI_GetChosenTarget(client->recorder));
            return 1;
        }
    }
    unsigned n = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (legal[i]) slots[n++] = i;
    unsigned pick = slots[lab_random(&lab_match.seed, n)];
    automatic_move(client, BTL_POKEPARAM_GetMoveId(mon, pick));
    return 1;
}

/* -1 keeps the native action controller, 0 waits, 1 advances this slot.
 * When a trainer is down to their last battler, give them control even if
 * the survivor is standing in the second position. */
int lab_action(BtlClient *client)
{
    if (client->clientId != lab_match.guest)
        return !lab_match.local && lab_match.ai == EASY ? cpu_action(client) : -1;
    if (lab_match.format != LAB_PARTNER || client->slotIndex != 1 ||
        BTL_POKEPARAM_IsFainted(BTL_SLOT_GetPoke(client->sideData, 0))) return -1;
    if (!lab_match.local) return cpu_action(client);

    /* A local trainer's AI may simulate damage over multiple ticks.
     * Only the chosen action travels. Keep prediction rolls out of the
     * battle RNG even when the VM yields in the middle of a decision. */
    BtlRngState saved = gBtlCalcWork.rng;
    int done = cpu_action(client);
    gBtlCalcWork.rng = saved;
    return done;
}

/* The animation clocks are independent. Compare canonical party order,
 * HP, conditions and the combat RNG at the server command boundary. */
static uint32_t state_check(BtlClient *client)
{
    u64 seed = gBtlCalcWork.rng.seed;
    uint32_t check = (uint32_t)(seed ^ (seed >> 32));
    for (int j = 0; j < 2; ++j) {
        struct BtlSideSlot *s = BTL_SIDE_GetSlotOfClient(client->side, j);
        for (unsigned i = 0; i < BTL_SLOT_GetCount(s); ++i) {
            struct BtlPokeParam *m = BTL_SLOT_GetPoke(s, i);
            check = check * 16777619u ^ ((u32)m->hp << 16) ^ m->maxHp;
            check = check * 16777619u ^ BTL_POKEPARAM_GetSpecies(m) ^
                    (BTL_POKEPARAM_GetPokeId(m) << 16) ^
                    ((u32)BTL_POKEPARAM_GetMajorStatusIndex(m) << 24);
        }
    }
    return check;
}

static u8 turn_number(BtlClient *client)
{
    struct BtlServerFlow *flow = BTL_MAIN_GetServerFlow(client->main);
    return flow ? BTL_SERVER_FLOW_GetTurnCount(flow) : 0;
}

static int describe_action(BtlClient *client, unsigned i, LabReply *r, int replace)
{
    union BtlAction *a = client->actions + i;
    struct BtlPokeParam *m = BTL_SLOT_GetPoke(client->sideData, i);
    if (!replace && BTL_CLIENT_IsActionForced(client, m, NULL)) {
        r->kind = LAB_FORCED;
        return 1;
    }
    switch (BTL_ACTION_GetKind(a)) {
    case 0:
        r->kind = LAB_FORCED;
        return 1;
    case 1: {
        u16 move = BTL_ACTION_GetFightMove(a);
        r->kind = LAB_MOVE;
        r->index = move == STRUGGLE ? 4 : BTL_POKEPARAM_FindMoveSlot(m, move);
        r->target = a->fight.targetPos;
        return !replace && (move == STRUGGLE || r->index < 4);
    }
    case 3:
        if (BTL_ACTION_IsChangeDepleted(a)) {
            r->kind = LAB_DEPLETED;
            return replace;
        }
        r->kind = LAB_CHANGE;
        r->index = a->change.memberIndex;
        r->target = a->change.posIndex;
        return 1;
    case 4:
        r->kind = LAB_RUN;
        return !replace;
    default:
        return 0;
    }
}

int lab_commit(BtlClient *client, int replace)
{
    if (!lab_is_local() || lab_disconnected()) return 1;
    LabCommand c = {.replace = replace, .turn = turn_number(client), .check = state_check(client)};
    c.count = client->sendSize / 4;
    if (!c.count || c.count > client->slotCount || c.count > 2) {
        lab_sync_error();
        return 1;
    }
    for (unsigned i = 0; i < c.count; ++i) {
        if (!describe_action(client, i, &c.actions[i], replace)) {
            ctr_event("Lab unsupported action", i, BTL_ACTION_GetKind(&client->actions[i]));
            lab_sync_error();
            return 1;
        }
    }
    int sent = lab_send_command(&c);
    if (sent > 0) ctr_event("Lab sent", c.turn, c.check);
    return sent != 0;
}

/* Even with a valid session, rebuild all moves and targets against our
 * own battle state. An invalid choice stops the match at this boundary. */
static int apply_action(BtlClient *client, LabReply r, int after_run)
{
    union BtlAction *a = client->actionCursor;
    struct BtlPokeParam *m = client->activeMon;
    if (BTL_CLIENT_IsActionForced(client, m, a)) return r.kind == LAB_FORCED;
    if (after_run) {
        BTL_ACTION_SetNone(a);
        return r.kind == LAB_FORCED;
    }
    if (r.kind == LAB_RUN) {
        BTL_ACTION_SetEscape(a);
        return 1;
    }
    if (r.kind == LAB_CHANGE) {
        u8 blocker;
        u16 ability;
        if (r.target != client->slotIndex || r.index >= 6 ||
            !(reserves(client) & (1u << r.index)) || BTL_POKEPARAM_HasSick(m, 0x21) ||
            BTL_CLIENT_GetEscapeBlocker(client, m, &blocker, &ability) != 4) return 0;
        BTL_CLIENT_SetSlotOrder(client, client->slotIndex, r.index);
        BTL_ACTION_SetChange(a, client->slotIndex, r.index);
        return 1;
    }
    if (r.kind != LAB_MOVE || r.index > 4 || r.target > 6) return 0;
    u8 legal[4];
    unsigned usable = BTL_CLIENT_BuildUsableMoveMask(client, m, legal);
    if (r.index == 4 ? usable != 4 : !legal[r.index]) return 0;
    u16 move = r.index == 4 ? STRUGGLE : BTL_POKEPARAM_GetMoveId(m, r.index);
    u8 mask = targets(client, move);
    if (r.target != 6 && (r.target >= 2 * client->slotCount ||
                          (mask && !(mask & (1u << r.target))))) return 0;
    BTL_ACTION_SetFight(a, move, r.target);
    return 1;
}

static int apply_replacements(BtlClient *client, const LabCommand *c)
{
    unsigned pairs = BTL_CLIENT_CollectOwnReceivedIds(client, client->pairs);
    unsigned mask = reserves(client);
    if (!pairs || !mask) {
        if (pairs) BTL_ACTION_SetChangeDepleted(client->actions);
        else BTL_ACTION_SetNone(client->actions);
        return c->count == 1 && c->actions[0].kind == (pairs ? LAB_DEPLETED : LAB_FORCED);
    }
    unsigned available = __builtin_popcount(mask);
    if (c->count != (pairs < available ? pairs : available)) return 0;
    unsigned open = 0;
    for (unsigned i = 0; i < pairs; ++i) {
        u8 owner, slot;
        BTL_MAIN_GetSlotClientAndNth(client->main, client->pairs[i], &owner, &slot);
        if (owner != client->clientId || slot >= client->slotCount) return 0;
        open |= 1u << slot;
    }
    for (unsigned i = 0; i < c->count; ++i) {
        LabReply r = c->actions[i];
        if (r.kind != LAB_CHANGE || r.target >= 2 || !(open & (1u << r.target)) ||
            r.index >= 6 || !(mask & (1u << r.index))) return 0;
        BTL_ACTION_SetChange(client->actions + i, r.target, r.index);
        open &= ~(1u << r.target);
        mask &= ~(1u << r.index);
    }
    return 1;
}

static int apply_command(BtlClient *client, const LabCommand *c, int replace)
{
    if (c->replace != replace || c->turn != turn_number(client) ||
        !c->count || c->count > 2 || c->check != state_check(client)) return 0;
    BTL_CLIENT_ClearSlotOrder(client);
    if (replace) return apply_replacements(client, c);
    if (c->count != client->slotCount) return 0;
    int ran = 0;
    for (unsigned i = 0; i < c->count; ++i) {
        client->slotIndex = i;
        client->activeMon = BTL_SLOT_GetPoke(client->sideData, i);
        client->actionCursor = client->actions + i;
        if (!apply_action(client, c->actions[i], ran)) return 0;
        ran |= c->actions[i].kind == LAB_RUN;
    }
    return 1;
}

int lab_receive(BtlClient *client, int replace)
{
    if (!lab_is_local()) return -1;
    LabCommand c;
    int ready = lab_recv_command(&c);
    if (!ready) return 0;
    if (ready > 0 && apply_command(client, &c, replace)) {
        ctr_event("Lab received", c.turn, c.check);
        client->sendData = (u8 *)client->actions;
        client->sendSize = c.count * 4;
        return 1;
    }
    if (ready > 0) {
        ctr_event("Lab mismatched state", c.check, state_check(client));
        lab_sync_error();
    }
    /* On loss, let the native automatic replacement step finish. Then
     * exit via Black's normal forfeit path at the next selection. */
    if (replace) return -1;
    BTL_ACTION_SetEscape(client->actions);
    if (client->slotCount > 1) BTL_ACTION_SetNone(client->actions + 1);
    client->sendData = (u8 *)client->actions;
    client->sendSize = client->slotCount * 4;
    return 1;
}
