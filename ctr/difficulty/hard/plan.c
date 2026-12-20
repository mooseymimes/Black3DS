/* Planned follow-ups (set-up moves, two-turn combos) for trainer singles and doubles; see plan.h */
#include "plan.h"

#define NEVER (-1000)
#define NO_KO 99
#define HORIZON 16              /* turns looked ahead; slower than that counts as no KO */
#define SLEEP_TURNS 2           /* Gen 5 sleep lasts 1-3 turns */

/* the battle as the formula sees it, and one "what if" (static: AiView is big for the stack) */
static AiView s_now, s_hyp;

typedef struct {
    u8 sure;                    /* Lock-On / Mind Reader: the next move cannot miss */
    u8 crit;                    /* extra crit stages (Focus Energy) */
    u8 charge;                  /* Charge: the next Electric move is doubled */
    u8 curl;                    /* Defense Curl: Rollout / Ice Ball doubled */
    u8 foe_skip;                /* turns the foe cannot act (our sleep move) */
} Mods;

static const Mods s_none;

static int has_type(const AiMon *m, u8 t)
{
    return m->types[0] == t || m->types[1] == t;
}

static int is_move(u16 m, const u16 *list, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (list[i] == m) return 1;
    return 0;
}

#define IN(m, arr) is_move((m), (arr), (int)(sizeof(arr) / sizeof((arr)[0])))

static const u16 s_sleep[] = {MOVE_SPORE, MOVE_SLEEP_POWDER, MOVE_HYPNOSIS, MOVE_LOVELY_KISS, MOVE_SING,
                              MOVE_GRASSWHISTLE, MOVE_DARK_VOID};
static const u16 s_para[] = {MOVE_THUNDER_WAVE, MOVE_STUN_SPORE, MOVE_GLARE};
static const u16 s_ohko[] = {MOVE_FISSURE, MOVE_GUILLOTINE, MOVE_HORN_DRILL, MOVE_SHEER_COLD};
static const u16 s_twoturn[] = {MOVE_SOLARBEAM, MOVE_SKY_ATTACK, MOVE_RAZOR_WIND, MOVE_SKULL_BASH,
                                MOVE_DIG, MOVE_FLY, MOVE_BOUNCE, MOVE_DIVE, MOVE_SHADOW_FORCE,
                                MOVE_FREEZE_SHOCK, MOVE_ICE_BURN, MOVE_SKY_DROP};
static const u16 s_recharge[] = {MOVE_HYPER_BEAM, MOVE_GIGA_IMPACT, MOVE_BLAST_BURN, MOVE_HYDRO_CANNON,
                                 MOVE_FRENZY_PLANT, MOVE_ROCK_WRECKER, MOVE_ROAR_OF_TIME};
/* never part of a plan: they end or risk the race in other ways */
static const u16 s_noplan[] = {MOVE_FOCUS_PUNCH, MOVE_EXPLOSION, MOVE_SELFDESTRUCT, MOVE_FINAL_GAMBIT,
                               MOVE_MEMENTO, MOVE_FAKE_OUT};

static int up(const AiMon *m)
{
    return m->present && m->hp;
}

static int has_move(const AiMon *m, u16 mv)
{
    int i;
    for (i = 0; i < 4; i++)
        if (m->moves[i] == mv && m->pp[i]) return 1;
    return 0;
}

/* a formula-only copy of the battle */
static void formula_view(AiView *dst, const AiView *src)
{
    *dst = *src;
    dst->self.active = 0;
    dst->foe.active = 0;
    dst->foe2.active = 0;
    dst->ally.active = 0;
}

/* expected damage multiplier x16 from critical hits (a Gen 5 crit doubles damage) */
static int crit_x16(const AiMon *atk, const AiMon *def, u16 mv, int extra)
{
    int st = ai_move(mv)->crit_stage + extra;
    if (def->ability == ABILITY_BATTLE_ARMOR || def->ability == ABILITY_SHELL_ARMOR) return 16;
    if (atk->vflags & V_FOCUS_ENERGY) st += 2;
    if (atk->item == ITEM_SCOPE_LENS || atk->item == ITEM_RAZOR_CLAW) st++;
    if (atk->ability == ABILITY_SUPER_LUCK) st++;
    /* crit chance 1/16, 1/8, 1/4, 1/3, 1/2 */
    return st <= 0 ? 17 : st == 1 ? 18 : st == 2 ? 20 : st == 3 ? 21 : 24;
}

/* expected damage per use as % of def's current hp (uncapped) */
static int move_pct(const AiView *w, const AiMon *atk, const AiMon *def, u16 mv, int sure, int crit)
{
    u16 lo, hi;
    int pct;
    if (!def->hp) return 0;
    ai_damage_range(w, atk, def, atk == &w->self ? &w->foe_side : &w->self_side, mv, 0, &lo, &hi);
    if (!hi) return 0;
    pct = (lo + hi) / 2 * 100 / def->hp;
    pct = pct * crit_x16(atk, def, mv, crit) / 16;
    return sure ? pct : pct * ai_acc_pct(w, atk, def, mv) / 100;
}

static int weather_of(const AiView *w)
{
    if (w->self.ability == ABILITY_CLOUD_NINE || w->self.ability == ABILITY_AIR_LOCK ||
        w->foe.ability == ABILITY_CLOUD_NINE || w->foe.ability == ABILITY_AIR_LOCK)
        return WEATHER_NONE;
    return w->weather;
}

static int residual_units(const AiView *w, const AiMon *m, int turn)
{
    int r = 0, wx = weather_of(w);   /* sixteenths of max hp */
    if (!m->hp) return 0;
    if (m->ability != ABILITY_MAGIC_GUARD) {
        if ((m->status == ST_POISON || m->status == ST_TOXIC) && m->ability == ABILITY_POISON_HEAL) r -= 2;
        else if (m->status == ST_POISON || m->status == ST_BURN) r += 2;
        else if (m->status == ST_TOXIC) r += m->status_turns + turn > 15 ? 15 : m->status_turns + turn;
        if (m->ability != ABILITY_OVERCOAT) {
            if (wx == WEATHER_SAND && !has_type(m, TYPE_ROCK) && !has_type(m, TYPE_GROUND) &&
                !has_type(m, TYPE_STEEL) && m->ability != ABILITY_SAND_VEIL && m->ability != ABILITY_SAND_RUSH &&
                m->ability != ABILITY_SAND_FORCE)
                r += 1;
            if (wx == WEATHER_HAIL && !has_type(m, TYPE_ICE) && m->ability != ABILITY_ICE_BODY &&
                m->ability != ABILITY_SNOW_CLOAK)
                r += 1;
        }
        if (wx == WEATHER_SUN && (m->ability == ABILITY_DRY_SKIN || m->ability == ABILITY_SOLAR_POWER)) r += 2;
    }
    if (wx == WEATHER_HAIL && m->ability == ABILITY_ICE_BODY) r -= 1;
    if (wx == WEATHER_RAIN && m->ability == ABILITY_RAIN_DISH) r -= 1;
    if (wx == WEATHER_RAIN && m->ability == ABILITY_DRY_SKIN) r -= 2;
    if (m->item == ITEM_LEFTOVERS || (m->item == ITEM_BLACK_SLUDGE && has_type(m, TYPE_POISON))) r -= 1;
    return r;
}

int ai_plan_residual(const AiView *v, const AiMon *m, int turn)
{
    int units = residual_units(v, m, turn);
    if (m->vflags & V_LEECH_SEED && m->ability != ABILITY_MAGIC_GUARD) units += 2;
    int hp = units * m->maxhp / 16;
    return hp || !units ? hp : units < 0 ? -1 : 1;
}

static int resid_pct(const AiView *w, const AiMon *m, int turn)
{
    return m->hp ? residual_units(w, m, turn) * 100 * m->maxhp / 16 / m->hp : 0;
}

/* turns until def drops: hits of p_boost for the first boost_turns turns, then p_plain;
 * roll = Rollout / Ice Ball (each hit doubles, five hits); plus def's residual damage */
static int ko_turns(const AiView *w, const AiMon *def, int p_boost, int boost_turns, int p_plain, int roll)
{
    int t, dealt = 0;
    if (p_boost <= 0 && p_plain <= 0 && resid_pct(w, def, 1) <= 0) return NO_KO;
    for (t = 1; t <= HORIZON; t++) {
        int h = t <= boost_turns ? p_boost : p_plain;
        if (roll) h = t <= 5 ? h << (t - 1) : h;
        dealt += h;
        if (dealt >= 100) return t;
        dealt += resid_pct(w, def, t);
        if (dealt >= 100) return t;
    }
    return NO_KO;
}

/* our fastest KO in w with one move used every turn; *pct_out = that move's damage per turn */
static int our_turns(const AiView *w, const Mods *m, u16 skip, u16 *best_mv, int *pct_out)
{
    const AiMon *s = &w->self, *f = &w->foe;
    int i, best = NO_KO, best_pct = 0;
    if (best_mv) *best_mv = 0;
    for (i = 0; i < 4; i++) {
        u16 mv = s->moves[i];
        int plain, boost, bturns = 0, roll, t;
        if (!mv || !s->pp[i] || mv == skip || !ai_is_damaging(mv) || IN(mv, s_noplan)) continue;
        if (mv == MOVE_SNORE && s->status != ST_SLEEP) continue;
        plain = boost = move_pct(w, s, f, mv, 0, m->crit);
        roll = mv == MOVE_ROLLOUT || mv == MOVE_ICE_BALL;
        if (roll && m->curl) { plain *= 2; boost *= 2; }
        if (IN(mv, s_twoturn) && s->item != ITEM_POWER_HERB && !(mv == MOVE_SOLARBEAM && w->weather == WEATHER_SUN))
            plain = boost = plain / 2;          /* one hit every two turns */
        if (IN(mv, s_recharge)) plain /= 2;
        if (m->sure) { boost = move_pct(w, s, f, mv, 1, m->crit); bturns = 1; }
        if (m->charge && ai_move_type(w, s, mv) == TYPE_ELECTRIC) { boost *= 2; bturns = 1; }
        /* boosts that only last while the foe sleeps, or that cure the status they double */
        if (f->status == ST_SLEEP && (mv == MOVE_DREAM_EATER || mv == MOVE_WAKE_UP_SLAP ||
                                      (mv == MOVE_HEX && m->foe_skip))) {
            AiMon awake = *f;
            awake.status = ST_NONE;
            bturns = mv == MOVE_WAKE_UP_SLAP ? 1 : m->foe_skip ? m->foe_skip : 1;
            plain = mv == MOVE_DREAM_EATER ? 0 : move_pct(w, s, &awake, mv, 0, m->crit);
        } else if (mv == MOVE_DREAM_EATER) {
            continue;
        } else if (mv == MOVE_SMELLINGSALT && f->status == ST_PARALYSIS) {
            AiMon cured = *f;
            cured.status = ST_NONE;
            bturns = 1;
            plain = move_pct(w, s, &cured, mv, 0, m->crit);
        }
        t = ko_turns(w, f, boost, bturns, plain, roll);
        if (t < best || (t == best && boost > best_pct)) {
            best = t;
            best_pct = boost;
            if (best_mv) *best_mv = mv;
        }
    }
    if (pct_out) *pct_out = best_pct > 100 ? 100 : best_pct;
    return best;
}

/* f's best hit on us per turn (max roll, like decide.c's danger check), % of our current hp */
static int foe_hit(const AiView *w, const AiMon *f)
{
    const AiMon *s = &w->self;
    int i, best = 0;
    for (i = 0; i < 4; i++) {
        u16 lo, hi, mv = f->moves[i];
        int p;
        if (!mv || !f->pp[i] || !ai_is_damaging(mv)) continue;
        ai_damage_range(w, f, s, &w->self_side, mv, 0, &lo, &hi);
        p = s->hp ? hi * 100 / s->hp : 0;
        if (ai_acc_pct(w, f, s, mv) < 60) p /= 2;
        if (p > best) best = p;
    }
    if (f->status == ST_PARALYSIS) best = best * 3 / 4;
    return best;
}

/* the foe's fastest KO on us, plus turns it can't act; a faster foe still gets this turn's hit in
 * before our sleep move lands. Doubles: both foes' best hits every turn, and only the target sleeps */
static int foe_turns(const AiView *w, int skip, int we_first)
{
    const AiMon *s = &w->self;
    int best = foe_hit(w, &w->foe), other, t, dealt = 0;
    if (!up(&w->foe2)) {
        t = ko_turns(w, s, best, 0, best, 0);
        return t >= NO_KO || (t == 1 && !we_first) ? t : t + skip;
    }
    other = foe_hit(w, &w->foe2);
    if (best + other <= 0 && resid_pct(w, s, 1) <= 0) return NO_KO;
    for (t = 1; t <= HORIZON; t++) {
        int asleep = we_first ? t <= skip : t > 1 && t <= skip + 1;
        dealt += other + (asleep ? 0 : best);
        if (dealt >= 100) return t;
        dealt += resid_pct(w, s, t);
        if (dealt >= 100) return t;
    }
    return NO_KO;
}

static int moves_first(const AiView *w)
{
    int a = ai_effective_speed(w, &w->self, &w->self_side), b = ai_effective_speed(w, &w->foe, &w->foe_side);
    return w->trick_room ? a < b : a > b;
}

void ai_plan_race_now(const AiView *v, AiRace *r)
{
    formula_view(&s_now, v);
    r->our_turns = our_turns(&s_now, &s_none, 0, &r->best, &r->our_pct);
    r->first = moves_first(&s_now);
    r->foe_turns = foe_turns(&s_now, s_now.foe.status == ST_SLEEP ? 1 : 0, 1);
}

/* we knock it out first (no KO within the horizon is never a win) */
static int wins(int ours, int theirs, int first)
{
    if (ours >= NO_KO) return 0;
    return first ? ours <= theirs : ours < theirs;
}

/* debug: the last plan priced (ours, theirs, first, value) */
int g_plan_dbg[4];

/* setup_value's tempo idea on decide.c's scale: the plan is worth our best attack now plus 15
 * per turn it saves (up to 3), or plus 40 (and 10 per spare turn) if it turns a lost race, or one
 * we could not finish at all, into a won one */
static int price(const AiRace *now, int ours, int theirs, int first)
{
    int val = 0;
    if (ours < NO_KO && wins(ours, theirs, first)) {
        if (!wins(now->our_turns, now->foe_turns, now->first)) {
            int margin = theirs - ours;
            val = now->our_pct + 40 + 10 * (margin > 2 ? 2 : margin < 0 ? 0 : margin);
        } else if (now->our_turns > ours) {
            int gain = now->our_turns - ours;
            val = now->our_pct + 15 * (gain > 3 ? 3 : gain);
        }
    }
    g_plan_dbg[0] = ours;
    g_plan_dbg[1] = theirs;
    g_plan_dbg[2] = first;
    g_plan_dbg[3] = val;
    return val;
}

/* the race in s_hyp after `setup` turns spent on the plan */
static int tempo(const AiRace *now, const Mods *m, int setup, u16 skip)
{
    int ours = setup + our_turns(&s_hyp, m, skip, 0, 0);
    int first = moves_first(&s_hyp);
    return price(now, ours, foe_turns(&s_hyp, m->foe_skip, now->first), first);
}

static int acc_of(const AiView *v, u16 mv)
{
    return ai_acc_pct(v, &v->self, &v->foe, mv);
}

/* Leer / Tail Whip / Screech / Fake Tears / Metal Sound before hits of that category */
static int plan_drop(const AiView *v, const AiRace *now, u16 mv)
{
    const AiMon *s = &v->self, *f = &v->foe;
    const AiMoveData *md = ai_move(mv);
    int k, i, applied = 0;
    if ((f->vflags & V_SUBSTITUTE) || v->foe_side.mist || f->ability == ABILITY_CLEAR_BODY ||
        f->ability == ABILITY_WHITE_SMOKE || f->ability == ABILITY_CONTRARY || f->ability == ABILITY_DEFIANT ||
        f->ability == ABILITY_MAGIC_BOUNCE)
        return 0;
    formula_view(&s_hyp, v);
    for (k = 0; k < 3; k++) {
        int st = md->stats[k], amt = md->stages[k], cat = st == 2 ? CAT_PHYSICAL : CAT_SPECIAL, partner = 0;
        if (amt >= 0 || (st != 2 && st != 4)) continue;
        if (st == 2 && f->ability == ABILITY_BIG_PECKS) continue;
        if (f->stage[st - 1] <= -2) continue;   /* already down: no repeat plans */
        for (i = 0; i < 4; i++)
            if (s->moves[i] && s->pp[i] && ai_move(s->moves[i])->category == cat && ai_move(s->moves[i])->power)
                partner = 1;
        if (!partner) continue;
        if (f->ability == ABILITY_SIMPLE) amt *= 2;
        amt += s_hyp.foe.stage[st - 1];
        s_hyp.foe.stage[st - 1] = (s8)(amt < -6 ? -6 : amt);
        applied = 1;
    }
    return applied ? tempo(now, &s_none, 1, 0) * acc_of(v, mv) / 100 : 0;
}

/* status first, then the move it powers up: Venoshock, Hex, SmellingSalt, Dream Eater, Wake-Up Slap */
static int plan_status(const AiView *v, const AiRace *now, u16 mv)
{
    const AiMon *s = &v->self, *f = &v->foe;
    Mods m = s_none;
    u8 st;
    int partner;
    if (IN(mv, s_sleep)) st = ST_SLEEP;
    else if (IN(mv, s_para)) st = ST_PARALYSIS;
    else if (mv == MOVE_WILL_O_WISP) st = ST_BURN;
    else if (mv == MOVE_TOXIC) st = ST_TOXIC;
    else if (mv == MOVE_POISONPOWDER || mv == MOVE_POISON_GAS) st = ST_POISON;
    else return 0;
    partner = has_move(s, MOVE_HEX) ||
              ((st == ST_POISON || st == ST_TOXIC) && has_move(s, MOVE_VENOSHOCK)) ||
              (st == ST_PARALYSIS && has_move(s, MOVE_SMELLINGSALT)) ||
              (st == ST_SLEEP && (has_move(s, MOVE_DREAM_EATER) || has_move(s, MOVE_WAKE_UP_SLAP)));
    if (!partner || f->status || f->ability == ABILITY_MAGIC_BOUNCE) return 0;
    if (f->ability == ABILITY_SYNCHRONIZE && st != ST_SLEEP) return 0;   /* it would come back at us */
    formula_view(&s_hyp, v);
    s_hyp.foe.status = st;
    s_hyp.foe.status_turns = 0;
    if (st == ST_SLEEP) m.foe_skip = f->ability == ABILITY_EARLY_BIRD ? 1 : SLEEP_TURNS;
    return tempo(now, &m, 1, 0) * acc_of(v, mv) / 100;
}

/* Rain Dance -> Thunder / Hurricane, Sunny Day -> SolarBeam, Hail -> Blizzard */
static int plan_weather(const AiView *v, const AiRace *now, u16 mv)
{
    const AiMon *s = &v->self, *f = &v->foe;
    u8 w;
    int partner;
    if (s->ability == ABILITY_CLOUD_NINE || s->ability == ABILITY_AIR_LOCK || f->ability == ABILITY_CLOUD_NINE ||
        f->ability == ABILITY_AIR_LOCK)
        return 0;
    if (mv == MOVE_RAIN_DANCE) {
        w = WEATHER_RAIN;
        partner = has_move(s, MOVE_THUNDER) || has_move(s, MOVE_HURRICANE);
    } else if (mv == MOVE_SUNNY_DAY) {
        w = WEATHER_SUN;
        partner = has_move(s, MOVE_SOLARBEAM);
    } else if (mv == MOVE_HAIL) {
        w = WEATHER_HAIL;
        partner = has_move(s, MOVE_BLIZZARD);
    } else {
        return 0;
    }
    if (!partner || v->weather == w) return 0;
    formula_view(&s_hyp, v);
    s_hyp.weather = w;
    return tempo(now, &s_none, 1, 0);
}

/* moves whose own plan is a later move of ours: Lock-On, Focus Energy, Charge, Defense Curl */
static int plan_self(const AiView *v, const AiRace *now, u16 mv)
{
    const AiMon *s = &v->self;
    Mods m = s_none;
    int i, partner = 0;
    for (i = 0; i < 4; i++) {
        u16 x = s->moves[i];
        const AiMoveData *md;
        if (!x || !s->pp[i] || x == mv || !ai_is_damaging(x)) continue;
        md = ai_move(x);
        if (mv == MOVE_LOCK_ON || mv == MOVE_MIND_READER) partner |= IN(x, s_ohko) || (md->accuracy && md->accuracy <= 70);
        else if (mv == MOVE_FOCUS_ENERGY) partner |= md->crit_stage >= 1;
        else if (mv == MOVE_CHARGE) partner |= ai_move_type(v, s, x) == TYPE_ELECTRIC;
        else if (mv == MOVE_DEFENSE_CURL) partner |= x == MOVE_ROLLOUT || x == MOVE_ICE_BALL;
    }
    if (!partner) return 0;
    formula_view(&s_hyp, v);
    if (mv == MOVE_LOCK_ON || mv == MOVE_MIND_READER) {
        if (v->foe.vflags & V_SUBSTITUTE) return 0;
        m.sure = 1;
    } else if (mv == MOVE_FOCUS_ENERGY) {
        if (s->vflags & V_FOCUS_ENERGY) return 0;
        m.crit = 2;
    } else if (mv == MOVE_CHARGE) {
        m.charge = 1;
        if (s_hyp.self.stage[STAGE_SPD] < 6) s_hyp.self.stage[STAGE_SPD]++;
    } else {
        m.curl = 1;
        if (s_hyp.self.stage[STAGE_DEF] < 6) s_hyp.self.stage[STAGE_DEF]++;
    }
    return tempo(now, &m, 1, 0);
}

/* Rest while Sleep Talk keeps us attacking during the two turns asleep */
static int plan_rest(const AiView *v, const AiRace *now)
{
    const AiMon *s = &v->self;
    int i, n = 0, sum = 0, best = 0;
    if (!has_move(s, MOVE_SLEEP_TALK) || s->status == ST_SLEEP || s->hp >= s->maxhp ||
        (s->vflags & V_HEAL_BLOCK) || s->ability == ABILITY_INSOMNIA || s->ability == ABILITY_VITAL_SPIRIT)
        return 0;
    formula_view(&s_hyp, v);
    s_hyp.self.hp = s->maxhp;
    s_hyp.self.status = ST_NONE;   /* asleep, but cured of anything else; Sleep Talk handles the sleep */
    /* Sleep Talk calls one of the other moves at random */
    for (i = 0; i < 4; i++) {
        u16 x = s->moves[i];
        int p = 0;
        if (!x || x == MOVE_SLEEP_TALK || x == MOVE_REST) continue;
        n++;
        if (ai_is_damaging(x) && !IN(x, s_twoturn) && !IN(x, s_noplan)) p = move_pct(&s_hyp, &s_hyp.self, &s_hyp.foe, x, 0, 0);
        sum += p;
        if (p > best) best = p;
    }
    if (!n || !best) return 0;
    return price(now, 1 + ko_turns(&s_hyp, &s_hyp.foe, sum / n, SLEEP_TURNS, best, 0), foe_turns(&s_hyp, 0, 1),
                 moves_first(&s_hyp));
}

/* the best max-roll hit of f on c coming in (s_hyp.self), % of its hp */
static int incoming_hit(const AiMon *f, const AiMon *c)
{
    int i, worst = 0;
    if (!up(f)) return 0;
    for (i = 0; i < 4; i++) {
        u16 lo, hi;
        if (!f->moves[i] || !f->pp[i] || !ai_is_damaging(f->moves[i])) continue;
        ai_damage_range(&s_hyp, f, &s_hyp.self, &s_hyp.self_side, f->moves[i], 0, &lo, &hi);
        if (hi * 100 / c->hp > worst) worst = hi * 100 / c->hp;
    }
    return worst;
}

/* Baton Pass our boosts to a bench mon that can come in safely and use them. Doubles: the game
 * picks the mon that comes in (the AI does not switch there), so every bench mon must qualify
 * and the plan is worth what the worst of them makes of it */
static int plan_baton(const AiView *v, const AiRace *now)
{
    const AiMon *s = &v->self;
    int i, net = 0, slot, best = 0, dbl = up(&v->foe2) || up(&v->ally), any = 0;
    for (i = 0; i < STAGE_COUNT; i++) net += s->stage[i];
    if (net < 2) return 0;
    for (slot = 0; slot < v->party_count; slot++) {
        const AiMon *c = &v->party[slot];
        int incoming, val;
        if (slot == v->self_slot || !c->present || !c->hp) continue;
        if (up(&v->ally) && c->poke_id == v->ally.poke_id) continue;   /* already out next to us */
        formula_view(&s_hyp, v);
        s_hyp.self = *c;
        s_hyp.self.active = 0;
        for (i = 0; i < STAGE_COUNT; i++) s_hyp.self.stage[i] = s->stage[i];
        /* it must not be hit too hard coming in (the switch logic's 55% rule, hazards included;
         * doubles: both foes may hit it) */
        incoming = incoming_hit(&v->foe, c) + incoming_hit(&v->foe2, c);
        if (v->self_side.stealth_rock && c->ability != ABILITY_MAGIC_GUARD)
            incoming += 12 * ai_type_mult16(TYPE_ROCK, c) / 16;
        if (v->self_side.spikes && c->ability != ABILITY_LEVITATE && !has_type(c, TYPE_FLYING))
            incoming += 6 + 4 * v->self_side.spikes;
        val = incoming > 55 ? 0 : tempo(now, &s_none, 1, 0);
        if (dbl) {
            if (!val) return 0;
            if (!any || val < best) best = val;
            any = 1;
        } else if (val > best) {
            best = val;
        }
    }
    return best;
}

/* target codes 1 ally/self, 7 self, 10 field, 11 foe side, 12 own side; the rest aim at a mon */
static int aimed_at_foe(u16 mv)
{
    u8 t = ai_move(mv)->target;
    return t != 1 && t != 7 && t != 10 && t != 11 && t != 12;
}

int ai_plan_move(u16 mv)
{
    return mv == MOVE_SLEEP_TALK || IN(mv, s_sleep) || IN(mv, s_para) || mv == MOVE_WILL_O_WISP ||
           mv == MOVE_TOXIC || mv == MOVE_POISONPOWDER || mv == MOVE_POISON_GAS || mv == MOVE_RAIN_DANCE ||
           mv == MOVE_SUNNY_DAY || mv == MOVE_HAIL || mv == MOVE_LOCK_ON || mv == MOVE_MIND_READER ||
           mv == MOVE_FOCUS_ENERGY || mv == MOVE_CHARGE || mv == MOVE_DEFENSE_CURL || mv == MOVE_REST ||
           mv == MOVE_BATON_PASS || (ai_move(mv)->stages[0] < 0 && aimed_at_foe(mv));
}

int ai_plan_value(const AiView *v, int slot, const s16 score[4])
{
    const AiMon *s = &v->self;
    u16 mv = s->moves[slot];
    AiRace now;
    if (score[slot] <= NEVER / 2 || !mv || ai_is_damaging(mv) || !ai_plan_move(mv)) return 0;
    /* asleep: Sleep Talk is the only way to act (decide.c scores the dead attacks as usual) */
    if (mv == MOVE_SLEEP_TALK) {
        int i, best = 0;
        if (s->status != ST_SLEEP) return 0;
        for (i = 0; i < 4; i++)
            if (i != slot && s->moves[i] != MOVE_SNORE && score[i] > best) best = score[i];
        return best + 10;
    }
    ai_plan_race_now(v, &now);
    if (mv == MOVE_REST) return plan_rest(v, &now);
    if (mv == MOVE_BATON_PASS) return plan_baton(v, &now);
    if (mv == MOVE_RAIN_DANCE || mv == MOVE_SUNNY_DAY || mv == MOVE_HAIL) return plan_weather(v, &now, mv);
    if (mv == MOVE_LOCK_ON || mv == MOVE_MIND_READER || mv == MOVE_FOCUS_ENERGY || mv == MOVE_CHARGE ||
        mv == MOVE_DEFENSE_CURL)
        return plan_self(v, &now, mv);
    if (ai_move(mv)->stages[0] < 0) return plan_drop(v, &now, mv);
    return plan_status(v, &now, mv);
}

int ai_plan_adjust(const AiView *v, int slot, const s16 score[4])
{
    int sc = score[slot], pv = ai_plan_value(v, slot, score);
    return pv > 0 && pv > sc ? pv : sc;
}
