/* Gen 5 condition ids (WAZASICK); see re/battle_api.md 2.5 */
enum { COND_CONFUSION = 6, COND_INFATUATION = 7, COND_BIND = 8, COND_CURSE = 10, COND_TAUNT = 11,
       COND_TORMENT = 12, COND_DISABLE = 13, COND_YAWN = 14, COND_HEAL_BLOCK = 15,
       COND_LEECH_SEED = 18, COND_EMBARGO = 19, COND_PERISH = 20, COND_INGRAIN = 21,
       COND_BLOCK = 22, COND_ENCORE = 23, COND_MOVE_LOCK = 25, COND_CHARGE = 26, COND_CHOICE = 27 };

static ServerFlow *s_sf;

static void fill_mon(AiMon *a, BattleMon *m)
{
    int i;
    u32 st;
    a->present = m != 0;
    if (!m) return;
    a->species = Mon_GetSpecies(m);
    a->level = Mon_Get(m, 0x0F);
    Mon_SplitType(m, &a->types[0], &a->types[1]);
    if (a->types[0] > 16) a->types[0] = TYPE_NORMAL;
    if (a->types[1] > 16) a->types[1] = a->types[0];
    a->ability = Mon_Get(m, 0x11);
    a->item = Mon_GetHeldItem(m);
    a->hp = Mon_Get(m, 0x0D);
    a->maxhp = Mon_Get(m, 0x0E);
    a->stat[STAT_ATK] = Mon_GetRealStat(m, 8);
    a->stat[STAT_DEF] = Mon_GetRealStat(m, 9);
    a->stat[STAT_SPA] = Mon_GetRealStat(m, 10);
    a->stat[STAT_SPD] = Mon_GetRealStat(m, 11);
    a->stat[STAT_SPE] = Mon_GetRealStat(m, 12);
    for (i = 0; i < STAGE_COUNT; i++)
        a->stage[i] = (s8)(Mon_Get(m, 1 + i) - 6);
    st = Mon_GetStatus(m);
    a->status = st == 1 ? ST_PARALYSIS : st == 2 ? ST_SLEEP : st == 3 ? ST_FREEZE : st == 4 ? ST_BURN :
                st == 5 ? ST_POISON : ST_NONE;
    if (a->status == ST_POISON && Mon_GetCondCounter(m, 5) > 0) {
        a->status = ST_TOXIC;
        a->status_turns = Mon_GetCondCounter(m, 5);
    }
    for (i = 0; i < 4; i++) {
        if (i < Mon_GetMoveCount(m)) {
            a->moves[i] = Mon_GetMove(m, i);
            a->pp[i] = Mon_GetMovePP(m, i);
        } else {
            a->moves[i] = 0;
            a->pp[i] = 0;
        }
    }
    a->vflags = 0;
    if (Mon_HasCondition(m, COND_CONFUSION)) a->vflags |= V_CONFUSED;
    if (Mon_HasSubstitute(m)) a->vflags |= V_SUBSTITUTE;
    if (Mon_HasCondition(m, COND_LEECH_SEED)) a->vflags |= V_LEECH_SEED;
    if (Mon_HasCondition(m, COND_TAUNT)) a->vflags |= V_TAUNT;
    if (Mon_HasCondition(m, COND_TORMENT)) a->vflags |= V_TORMENT;
    if (Mon_HasCondition(m, COND_YAWN)) a->vflags |= V_YAWN;
    if (Mon_HasCondition(m, COND_INFATUATION)) a->vflags |= V_INFATUATED;
    if (Mon_HasCondition(m, COND_PERISH)) {
        a->vflags |= V_PERISH;
        a->status_turns = 3 - Mon_GetCondCounter(m, COND_PERISH);
    }
    if (Mon_HasCondition(m, COND_CURSE)) a->vflags |= V_CURSED;
    if (Mon_HasCondition(m, COND_INGRAIN)) a->vflags |= V_INGRAIN;
    if (Mon_HasCondition(m, COND_EMBARGO)) a->vflags |= V_EMBARGO;
    if (Mon_HasCondition(m, COND_HEAL_BLOCK)) a->vflags |= V_HEAL_BLOCK;
    if (Mon_HasCondition(m, COND_BIND) || Mon_HasCondition(m, COND_BLOCK) || Mon_HasCondition(m, COND_INGRAIN))
        a->vflags |= V_TRAPPED;
    if (Mon_HasCondition(m, COND_ENCORE)) {
        a->vflags |= V_ENCORE;
        a->locked_move = CondData_GetParam(Mon_GetCondData(m, COND_ENCORE));
    }
    if (Mon_HasCondition(m, COND_CHOICE)) {
        a->vflags |= V_CHOICE_LOCKED;
        a->locked_move = CondData_GetParam(Mon_GetCondData(m, COND_CHOICE));
    }
    if (Mon_HasCondition(m, COND_DISABLE)) {
        a->vflags |= V_DISABLED;
        a->disabled_move = CondData_GetParam(Mon_GetCondData(m, COND_DISABLE));
    }
    a->last_move = Mon_GetPrevMove(m);
    if (!a->last_move) a->vflags |= V_FIRST_TURN;
    if ((a->last_move == MOVE_PROTECT || a->last_move == MOVE_DETECT) && Mon_GetConsecutive(m))
        a->vflags |= V_PROTECTED;
    a->poke_id = Mon_GetPokeID(m);
}

static u32 side_layers(u8 side, u8 effect)
{
    return BTL_SERVER_FLOW_GetSideEffectEntry(s_sf, side, effect);
}
static void fill_side(AiSide *s, u8 side)
{
    s->reflect = SF_IsSideEffectActive(s_sf, side, 0) != 0;
    s->light_screen = SF_IsSideEffectActive(s_sf, side, 1) != 0;
    s->safeguard = SF_IsSideEffectActive(s_sf, side, 2) != 0;
    s->mist = SF_IsSideEffectActive(s_sf, side, 3) != 0;
    s->tailwind = SF_IsSideEffectActive(s_sf, side, 4) != 0;
    s->spikes = side_layers(side, 6);
    s->toxic_spikes = side_layers(side, 7);
    s->stealth_rock = SF_IsSideEffectActive(s_sf, side, 8) != 0;
}

#define SIM_MEMO 32   /* doubles: 3 targets x 4 moves plus both foes' moves against us */
static u32 s_sim_key[SIM_MEMO];
static u16 s_sim_val[SIM_MEMO];
static u8 s_sim_n;

/* per-battle memory (overlay bss is zeroed at each overlay load) */
static u16 s_last_switch_turn[4];
static u8 s_have_switched[4];
static AiHabits s_hab;   /* trainer battles: what the player has done so far (strategy.c) */

static int build_view(AiView *v, Client *cl, BattleMon *me, BattleMon *foe)
{
    MainModule *mm = CL_MM(cl);
    PokeCon *pc = CL_POKECON(cl);
    BattleParty *party = CL_PARTY(cl);
    u8 i, n, mypos, foepos;
    {
        u32 k;
        u8 *raw = (u8 *)v;
        for (k = 0; k < sizeof(AiView); k++) raw[k] = 0;
    }
    s_sf = Main_GetServerFlow(mm);
    s_sim_n = 0;
    fill_mon(&v->foe, foe);
    v->foe.active = 1;
    foepos = Main_PokeIDToPos(mm, pc, v->foe.poke_id);
    if (me) {
        fill_mon(&v->self, me);
        mypos = Main_PokeIDToPos(mm, pc, v->self.poke_id);
        v->self.active = 1;
    } else {
        mypos = foepos ^ 1;
    }
    v->foe_pos = foepos;
    n = Party_GetCount(party);
    if (n > AI_MAX_PARTY) n = AI_MAX_PARTY;
    v->party_count = n;
    v->self_slot = 0xFF;
    for (i = 0; i < n; i++) {
        BattleMon *m = Party_GetMember(party, i);
        if (!m) continue;
        fill_mon(&v->party[i], m);
        if (!Mon_CanBattle(m)) v->party[i].present = 0;
        if (m == me) v->self_slot = i;
    }
    v->foe_remaining = Party_CountAlive(PokeCon_GetParty(pc, Main_PosToClient(mm, foepos)));
    fill_side(&v->self_side, mypos & 1);
    fill_side(&v->foe_side, foepos & 1);
    {
        u8 w = Field_GetWeather();
        v->weather = w <= 4 ? w : 0;
    }
    v->trick_room = Field_CheckEffect(1) != 0;
    v->gravity = Field_CheckEffect(2) != 0;
    v->turn = SF_GetTurnCount(s_sf);
    v->rng = MtRand();
    v->recent_switch = s_have_switched[CL_ID(cl) & 3] && v->turn <= s_last_switch_turn[CL_ID(cl) & 3] + 1;
    return mypos;
}

/* game damage simulator for active-vs-active (handles every ability/item event);
 * memoised per decision because the scorer asks for the same pair repeatedly */

int ai_sim_damage(const AiView *v, const AiMon *atk, const AiMon *def, u16 move)
{
    u32 key;
    int i;
    (void)v;
    if (!atk->active || !def->active || !s_sf) return -1;
    key = 0x80000000u | ((u32)atk->poke_id << 24) | ((u32)def->poke_id << 16) | move;
    for (i = 0; i < s_sim_n; i++)
        if (s_sim_key[i] == key) return s_sim_val[i];
    i = s_sim_n < SIM_MEMO ? s_sim_n++ : (key & (SIM_MEMO - 1));
    s_sim_key[i] = key;
    s_sim_val[i] = SF_SimDamage(s_sf, atk->poke_id, def->poke_id, move, 1, 0);
    return s_sim_val[i];
}

static BattleMon *live_front(PokeCon *pc, u8 pos)
{
    BattleMon *m = PokeCon_GetFrontMon(pc, pos);
    return m && !Mon_IsFainted(m) ? m : 0;
}

/* doubles: alive mons in the party of the foe at pos that are not on the field (the two foes may
 * belong to two players in a multi battle) */
static u8 bench_behind(MainModule *mm, PokeCon *pc, u8 pos)
{
    u8 cl = Main_PosToClient(mm, pos), out = 0, alive, p;
    alive = Party_CountAlive(PokeCon_GetParty(pc, cl));
    for (p = pos & 1; p < 4; p += 2)
        if (live_front(pc, p) && Main_PosToClient(mm, p) == cl) out++;
    return alive > out ? alive - out : 0;
}

/* the decision of the first AI mon of each side this turn, read by its partner (both mons of a
 * trainer, or two trainers sharing a side, call hook_select one after the other in the same turn) */
static AiPlan s_plan[2];
static u16 s_plan_turn[2];
