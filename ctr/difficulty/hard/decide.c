/* Move / switch decision for singles. Scores are "points"; higher is better.
 * Damaging moves score by expected % of the foe's current HP removed (KO = 100) plus
 * situational bonuses; status moves by hand-tuned rules. */
#include "ai.h"
#include "plan.h"
#ifdef AI_DEBUG
#include <stdio.h>
#endif

#define NEVER (-1000)
extern unsigned ctr_difficulty;

/* debug snapshot of the last decision (read by tools/scenario_test.py) */
int g_ai_dbg[12];

static u32 rng_next(u32 *s)
{
    *s = *s * 1103515245u + 24691u;
    return *s >> 16;
}

static int has_type(const AiMon *m, u8 t)
{
    return m->types[0] == t || m->types[1] == t;
}

/* Cloud Nine / Air Lock on the field cancels weather */
static int no_weather(const AiMon *m)
{
    return m->present && (m->ability == ABILITY_CLOUD_NINE || m->ability == ABILITY_AIR_LOCK);
}

static int is_move(u16 m, const u16 *list, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (list[i] == m) return 1;
    return 0;
}

/* expected damage (avg roll * accuracy), capped at target hp */
static int exp_damage(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *side, u16 move,
                      u16 *lo_out, u16 *hi_out)
{
    u16 lo, hi;
    int avg;
    ai_damage_range(v, atk, def, side, move, 0, &lo, &hi);
    if (v->dmg_scale) {   /* spread move hitting several targets */
        lo = lo * v->dmg_scale / 100;
        hi = hi * v->dmg_scale / 100;
    }
    if (lo_out) *lo_out = lo;
    if (hi_out) *hi_out = hi;
    avg = (lo + hi) / 2 * ai_acc_pct(v, atk, def, move) / 100;
    return avg > def->hp ? def->hp : avg;
}

static int usable(const AiMon *m, int slot)
{
    u16 mv = m->moves[slot];
    if (!mv || !m->pp[slot]) return 0;
    if ((m->vflags & V_CHOICE_LOCKED) && m->locked_move && m->locked_move != mv) return 0;
    if ((m->vflags & V_ENCORE) && m->locked_move && m->locked_move != mv) return 0;
    if ((m->vflags & V_DISABLED) && m->disabled_move == mv) return 0;
    if ((m->vflags & V_TAUNT) && ai_move(mv)->category == CAT_STATUS && !ai_move(mv)->power) return 0;
    if ((m->vflags & V_TORMENT) && m->last_move == mv) return 0;
    return 1;
}

/* best max-roll damage atk can do to def with its known moves; returns move */
static int best_hit(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *side, int *max_out)
{
    int i, best = 0, bm = 0;
    for (i = 0; i < 4; i++) {
        u16 lo, hi;
        if (!atk->moves[i] || !atk->pp[i]) continue;
        ai_damage_range(v, atk, def, side, atk->moves[i], 0, &lo, &hi);
        if (ai_acc_pct(v, atk, def, atk->moves[i]) < 60) hi = hi / 2;
        if (hi > best) { best = hi; bm = atk->moves[i]; }
    }
    if (max_out) *max_out = best;
    return bm;
}

/* 1 if a outspeeds b (ties count as no) */
static int outspeeds(const AiView *v, const AiMon *a, const AiSide *as, const AiMon *b, const AiSide *bs)
{
    int sa = ai_effective_speed(v, a, as), sb = ai_effective_speed(v, b, bs);
    return v->trick_room ? sa < sb : sa > sb;
}

static int stat_boost_total(const AiMon *m)
{
    int i, t = 0;
    for (i = 0; i < STAGE_COUNT; i++)
        if (m->stage[i] > 0) t += m->stage[i];
    return t;
}

static const u16 s_sleep[] = {MOVE_SPORE, MOVE_SLEEP_POWDER, MOVE_HYPNOSIS, MOVE_LOVELY_KISS, MOVE_SING,
                              MOVE_GRASSWHISTLE, MOVE_DARK_VOID, MOVE_YAWN};
static const u16 s_para[] = {MOVE_THUNDER_WAVE, MOVE_STUN_SPORE, MOVE_GLARE};
static const u16 s_conf[] = {MOVE_CONFUSE_RAY, MOVE_SUPERSONIC, MOVE_SWEET_KISS, MOVE_TEETER_DANCE};
static const u16 s_recover[] = {MOVE_RECOVER, MOVE_ROOST, MOVE_SLACK_OFF, MOVE_SOFTBOILED,
                                MOVE_MILK_DRINK, MOVE_SYNTHESIS, MOVE_MOONLIGHT, MOVE_MORNING_SUN,
                                MOVE_HEAL_ORDER};
static const u16 s_recharge[] = {MOVE_HYPER_BEAM, MOVE_GIGA_IMPACT, MOVE_BLAST_BURN, MOVE_HYDRO_CANNON,
                                 MOVE_FRENZY_PLANT, MOVE_ROCK_WRECKER, MOVE_ROAR_OF_TIME};
static const u16 s_twoturn[] = {MOVE_SOLARBEAM, MOVE_SKY_ATTACK, MOVE_RAZOR_WIND, MOVE_SKULL_BASH,
                                MOVE_DIG, MOVE_FLY, MOVE_BOUNCE, MOVE_DIVE, MOVE_SHADOW_FORCE,
                                MOVE_FREEZE_SHOCK, MOVE_ICE_BURN, MOVE_SKY_DROP};
static const u16 s_selfdrop[] = {MOVE_OVERHEAT, MOVE_LEAF_STORM, MOVE_DRACO_METEOR, MOVE_PSYCHO_BOOST,
                                 MOVE_CLOSE_COMBAT, MOVE_SUPERPOWER, MOVE_V_CREATE, MOVE_HAMMER_ARM};
static const u16 s_pivot[] = {MOVE_U_TURN, MOVE_VOLT_SWITCH};
static const u16 s_phaze[] = {MOVE_ROAR, MOVE_WHIRLWIND, MOVE_DRAGON_TAIL, MOVE_CIRCLE_THROW};
static const u16 s_drain[] = {MOVE_GIGA_DRAIN, MOVE_DRAIN_PUNCH, MOVE_HORN_LEECH, MOVE_LEECH_LIFE,
                              MOVE_MEGA_DRAIN, MOVE_ABSORB, MOVE_DREAM_EATER};

#define IN(m, arr) is_move((m), (arr), (int)(sizeof(arr) / sizeof((arr)[0])))

/* value of raising our stats with this move (0 if pointless/unsafe) */
static int turns_to_ko(int pct)
{
    if (pct <= 0) return 99;
    return (100 + pct - 1) / pct;
}

static int setup_value(const AiView *v, const AiMoveData *md, int foe_max_pct, int can_ko_now, int our_pct)
{
    const AiMon *s = &v->self;
    int i, val = 0, hp_pct = s->hp * 100 / s->maxhp;
    if (can_ko_now) return 0;
    if (v->foe.ability == ABILITY_UNAWARE) return 0;
    for (i = 0; i < 3; i++) {
        int st = md->stats[i], amt = md->stages[i];
        if (!st || amt <= 0) continue;
        if (s->ability == ABILITY_CONTRARY) return NEVER / 10;
        /* stat ids: 1 atk 2 def 3 spa 4 spd 5 spe 6 acc 7 eva */
        if (st >= 1 && st <= 5) {
            int cur = s->stage[st - 1];
            int useful = 1;
            if (cur >= 6) continue;
            if (st == 1) useful = s->stat[STAT_ATK] >= s->stat[STAT_SPA] * 4 / 5;
            if (st == 3) useful = s->stat[STAT_SPA] >= s->stat[STAT_ATK] * 4 / 5;
            if (st == 5) useful = !outspeeds(v, s, &v->self_side, &v->foe, &v->foe_side);
            if (!useful) { val += 3; continue; }
            val += (cur >= 2 ? 6 : 18) * amt;
        } else if (st == 7) {
            val += 10 * amt;
        }
    }
    if (!val) return 0;
    /* tempo: does boosting now still KO sooner (counting the setup turn)? */
    {
        int i2, boost_atk = 0, boost_spa = 0, phys = s->stat[STAT_ATK] >= s->stat[STAT_SPA];
        for (i2 = 0; i2 < 3; i2++) {
            if (md->stats[i2] == 1) boost_atk += md->stages[i2];
            if (md->stats[i2] == 3) boost_spa += md->stages[i2];
        }
        if (phys ? boost_atk : boost_spa) {
            int st = s->stage[phys ? STAGE_ATK : STAGE_SPA];
            int b = phys ? boost_atk : boost_spa;
            int now_mult = st >= 0 ? 2 + st : 2, now_div = st >= 0 ? 2 : 2 - st;
            int nst = st + b > 6 ? 6 : st + b;
            int new_mult = nst >= 0 ? 2 + nst : 2, new_div = nst >= 0 ? 2 : 2 - nst;
            int boosted = our_pct * new_mult * now_div / (new_div * now_mult);
            int gain = turns_to_ko(our_pct) - (1 + turns_to_ko(boosted));
            val += gain >= 0 ? 10 + 15 * gain : -15;
        }
        if (v->foe_remaining >= 2) val += 10;   /* boosts carry into the next foe */
    }
    /* safety: the foe should not be able to take a big chunk while we set up */
    if (foe_max_pct >= hp_pct) return 0;
    if (foe_max_pct * 2 >= hp_pct) val /= 3;
    else if (foe_max_pct * 3 >= hp_pct) val = val * 2 / 3;
    if (hp_pct < 50) val /= 2;
    return val + 20;
}

static int status_move_score(const AiView *v, u16 move, int foe_max_pct, int we_faster, int can_ko_now,
                             int our_pct)
{
    const AiMon *s = &v->self, *f = &v->foe;
    const AiMoveData *md = ai_move(move);
    int hp_pct = s->hp * 100 / s->maxhp;
    int danger = foe_max_pct >= hp_pct;   /* foe can KO us this turn */
    int acc = ai_acc_pct(v, s, f, move);
    int fsub = (f->vflags & V_SUBSTITUTE) != 0;

    if (IN(move, s_sleep)) {
        if (f->status || fsub || v->foe_side.safeguard) return NEVER;
        if (f->ability == ABILITY_INSOMNIA || f->ability == ABILITY_VITAL_SPIRIT) return NEVER;
        if (f->ability == ABILITY_LEAF_GUARD && v->weather == WEATHER_SUN) return NEVER;
        if (move == MOVE_YAWN) return (f->vflags & V_YAWN) ? NEVER : 35;
        return (danger ? 35 : 75) * acc / 100;
    }
    if (IN(move, s_para)) {
        if (f->status || fsub || v->foe_side.safeguard || f->ability == ABILITY_LIMBER) return NEVER;
        if (move == MOVE_THUNDER_WAVE && (has_type(f, TYPE_GROUND) || ai_is_immune(v, s, f, move)))
            return NEVER;
        if (move == MOVE_GLARE && has_type(f, TYPE_GHOST)) return NEVER;
        return (we_faster ? 30 : 60) * acc / 100;
    }
    if (move == MOVE_WILL_O_WISP) {
        if (f->status || fsub || has_type(f, TYPE_FIRE) || f->ability == ABILITY_WATER_VEIL ||
            f->ability == ABILITY_FLASH_FIRE || f->ability == ABILITY_GUTS || v->foe_side.safeguard)
            return NEVER;
        return (f->stat[STAT_ATK] > f->stat[STAT_SPA] ? 65 : 25) * acc / 100;
    }
    if (move == MOVE_TOXIC || move == MOVE_POISONPOWDER || move == MOVE_POISON_GAS) {
        if (f->status || fsub || has_type(f, TYPE_POISON) || has_type(f, TYPE_STEEL) ||
            f->ability == ABILITY_IMMUNITY || f->ability == ABILITY_POISON_HEAL || v->foe_side.safeguard)
            return NEVER;
        return (move == MOVE_TOXIC ? 50 : 30) * acc / 100 - (danger ? 15 : 0);
    }
    if (IN(move, s_conf) || move == MOVE_SWAGGER || move == MOVE_FLATTER) {
        if ((f->vflags & V_CONFUSED) || fsub || f->ability == ABILITY_OWN_TEMPO) return NEVER;
        if (move == MOVE_SWAGGER && f->stat[STAT_ATK] > f->stat[STAT_SPA]) return 5;
        return 25 * acc / 100;
    }
    if (move == MOVE_LEECH_SEED) {
        if ((f->vflags & V_LEECH_SEED) || has_type(f, TYPE_GRASS) || fsub) return NEVER;
        return 35 * acc / 100;
    }
    if (IN(move, s_recover) || move == MOVE_WISH) {
        int heal = 50;
        if (move == MOVE_SYNTHESIS || move == MOVE_MOONLIGHT || move == MOVE_MORNING_SUN)
            heal = v->weather == WEATHER_SUN ? 66 : v->weather ? 25 : 50;
        if (hp_pct >= 80) return NEVER / 10;
        if (foe_max_pct >= heal + hp_pct - 5 && !we_faster) return 5;   /* can't out-heal */
        if (hp_pct < 35) return 85;
        if (hp_pct < 55) return 55;
        return 15;
    }
    if (move == MOVE_REST) {
        if (s->status == ST_SLEEP || hp_pct > 45) return NEVER / 10;
        return 45;
    }
    if (move == MOVE_STEALTH_ROCK) {
        if (v->foe_side.stealth_rock || v->foe_remaining < 2) return NEVER / 10;
        return danger ? 20 : (s->turns_out == 0 ? 55 : 40);
    }
    if (move == MOVE_SPIKES) {
        if (v->foe_side.spikes >= 3 || v->foe_remaining < 2) return NEVER / 10;
        return danger ? 15 : 35 - v->foe_side.spikes * 8;
    }
    if (move == MOVE_TOXIC_SPIKES) {
        if (v->foe_side.toxic_spikes >= 2 || v->foe_remaining < 2) return NEVER / 10;
        return danger ? 10 : 25;
    }
    if (move == MOVE_REFLECT || move == MOVE_LIGHT_SCREEN) {
        int phys = f->stat[STAT_ATK] >= f->stat[STAT_SPA];
        if (move == MOVE_REFLECT ? v->self_side.reflect : v->self_side.light_screen) return NEVER / 10;
        return (move == MOVE_REFLECT) == phys ? 40 : 10;
    }
    if (move == MOVE_PROTECT || move == MOVE_DETECT) {
        if (s->vflags & V_PROTECTED) return NEVER / 10;
        if (f->status == ST_TOXIC || f->status == ST_POISON || f->status == ST_BURN ||
            (f->vflags & V_LEECH_SEED) || (f->vflags & V_PERISH) || s->item == ITEM_LEFTOVERS)
            return 25;
        return 8;
    }
    if (move == MOVE_SUBSTITUTE) {
        if ((s->vflags & V_SUBSTITUTE) || hp_pct <= 30) return NEVER / 10;
        return foe_max_pct < 25 ? 45 : 10;
    }
    if (move == MOVE_TAUNT) {
        int i, statusers = 0;
        if (f->vflags & V_TAUNT) return NEVER / 10;
        for (i = 0; i < 4; i++)
            if (f->moves[i] && ai_move(f->moves[i])->category == CAT_STATUS) statusers++;
        return statusers ? 15 + 10 * statusers : 0;
    }
    if (move == MOVE_ENCORE) {
        if (!f->last_move || (f->vflags & V_ENCORE)) return NEVER / 10;
        if (ai_move(f->last_move)->category == CAT_STATUS) return 60;
        return 5;
    }
    if (IN(move, s_phaze) && md->category == CAT_STATUS) {
        int b = stat_boost_total(f);
        if (f->ability == ABILITY_SUCTION_CUPS || (f->vflags & V_INGRAIN)) return NEVER;
        return b >= 2 ? 40 + 10 * b : (v->foe_side.stealth_rock || v->foe_side.spikes ? 20 : 3);
    }
    if (move == MOVE_HAZE || move == MOVE_CLEAR_SMOG) {
        int b = stat_boost_total(f);
        return b >= 2 ? 35 + 10 * b : 0;
    }
    if (move == MOVE_TRICK_ROOM) {
        if (v->trick_room) return NEVER / 10;
        return !we_faster ? 45 : NEVER / 10;
    }
    if (move == MOVE_RAIN_DANCE || move == MOVE_SUNNY_DAY || move == MOVE_SANDSTORM || move == MOVE_HAIL) {
        u8 w = move == MOVE_RAIN_DANCE ? WEATHER_RAIN : move == MOVE_SUNNY_DAY ? WEATHER_SUN :
               move == MOVE_SANDSTORM ? WEATHER_SAND : WEATHER_HAIL;
        int i, gain = 0;
        if (v->weather == w) return NEVER / 10;
        if (no_weather(s) || no_weather(f) || no_weather(&v->foe2) || no_weather(&v->ally))
            return NEVER / 10;   /* Cloud Nine / Air Lock: the weather would do nothing */
        for (i = 0; i < 4; i++) {
            const AiMoveData *x = s->moves[i] ? ai_move(s->moves[i]) : 0;
            if (!x || !x->power) continue;
            if ((w == WEATHER_RAIN && x->type == TYPE_WATER) || (w == WEATHER_SUN && x->type == TYPE_FIRE)) gain += 12;
        }
        if ((w == WEATHER_RAIN && s->ability == ABILITY_SWIFT_SWIM) || (w == WEATHER_SUN && s->ability == ABILITY_CHLOROPHYLL) ||
            (w == WEATHER_SAND && s->ability == ABILITY_SAND_RUSH))
            gain += 25;
        return danger ? gain / 3 : gain;
    }
    if (move == MOVE_BELLY_DRUM) {
        if (hp_pct <= 55 || s->stage[STAGE_ATK] >= 6 || danger) return NEVER / 10;
        return foe_max_pct * 2 < hp_pct - 50 ? 70 : 0;
    }
    if (move == MOVE_PAIN_SPLIT) {
        int after = (s->hp + f->hp) / 2;
        return after > s->hp ? (after - s->hp) * 100 / s->maxhp : NEVER / 10;
    }
    if (move == MOVE_DESTINY_BOND) {
        return (danger && !we_faster) ? 0 : (danger ? 60 : NEVER / 10);
    }
    if (move == MOVE_PERISH_SONG) {
        return (f->vflags & V_PERISH) ? NEVER / 10 : 5;
    }
    if (move == MOVE_BATON_PASS || move == MOVE_HELPING_HAND || move == MOVE_FOLLOW_ME ||
        move == MOVE_SPLASH)
        return NEVER / 10;
    /* generic stat-raising / lowering moves */
    if (md->stats[0] && md->stages[0] > 0 && (md->target == 7 || md->target == 0x07))
        return setup_value(v, md, foe_max_pct, can_ko_now, our_pct);
    if (md->stats[0] && md->stages[0] < 0) {
        /* lowering foe's stats: mild value, more for their attacking stat */
        int st = md->stats[0];
        if (fsub || f->ability == ABILITY_CLEAR_BODY || f->ability == ABILITY_WHITE_SMOKE) return NEVER;
        if (f->stage[st > 0 && st <= 7 ? st - 1 : 0] <= -2) return 0;
        if ((st == 1 && f->stat[STAT_ATK] > f->stat[STAT_SPA]) || (st == 3 && f->stat[STAT_SPA] >= f->stat[STAT_ATK]))
            return 20 * acc / 100;
        if (st == 5 && !we_faster) return 18 * acc / 100;
        return 4;
    }
    if (md->stats[0] && md->stages[0] > 0)
        return setup_value(v, md, foe_max_pct, can_ko_now, our_pct);
    return 3;
}

static int damaging_move_score(const AiView *v, int slot, int foe_max_pct, int we_faster, u16 foe_best)
{
    const AiMon *s = &v->self, *f = &v->foe;
    u16 move = s->moves[slot];
    const AiMoveData *md = ai_move(move);
    u16 lo, hi;
    int dmg = exp_damage(v, s, f, &v->foe_side, move, &lo, &hi);
    int acc = ai_acc_pct(v, s, f, move);
    int hp_pct = s->hp * 100 / s->maxhp;
    int danger = foe_max_pct >= hp_pct;
    int score, ko_sure, ko_maybe, moves_first;

    if (hi == 0) return NEVER;
    score = dmg * 100 / (f->hp ? f->hp : 1);
    ko_sure = lo >= f->hp;
    ko_maybe = hi >= f->hp;
    moves_first = md->priority > 0 || (md->priority == 0 && we_faster);
    if (md->priority < 0) moves_first = 0;

    if (ko_sure) score += 60 * acc / 100;
    else if (ko_maybe) score += 25 * acc / 100;
    /* a KO before the foe can hit us back is worth a lot when we're in danger */
    if (danger && (ko_sure || ko_maybe)) score += moves_first ? 50 : -30;
    if (danger && !moves_first && !ko_maybe) score -= 10;
    if (md->priority > 0 && !we_faster && ko_maybe) score += 15;

    if (IN(move, s_recharge) && !ko_maybe) score -= 35;
    if (IN(move, s_twoturn) && !(move == MOVE_SOLARBEAM && v->weather == WEATHER_SUN) &&
        s->item != ITEM_POWER_HERB)
        score = score / 2 - 10;
    if (IN(move, s_selfdrop) && !ko_maybe) score -= 8;
    if (move == MOVE_EXPLOSION || move == MOVE_SELFDESTRUCT || move == MOVE_FINAL_GAMBIT ||
        move == MOVE_MEMENTO) {
        if (!(danger && !we_faster) && hp_pct > 25) return NEVER / 2;
        score -= 20;
    }
    if (move == MOVE_FAKE_OUT) {
        if (!(s->vflags & V_FIRST_TURN) || f->ability == ABILITY_INNER_FOCUS) return NEVER;
        score += 30;
    }
    if (move == MOVE_FOCUS_PUNCH) score -= 40;
    if (move == MOVE_DREAM_EATER && f->status != ST_SLEEP) return NEVER;
    if (move == MOVE_SNORE && s->status != ST_SLEEP) return NEVER;
    if (move == MOVE_SUCKER_PUNCH) {
        int i, attacks = 0;
        for (i = 0; i < 4; i++) if (f->moves[i] && ai_move(f->moves[i])->power) attacks++;
        score = score * (attacks >= 3 ? 9 : 6) / 10;
    }
    if (IN(move, s_pivot)) {
        /* worth more when this mon has a bad matchup */
        if (danger || dmg * 100 / (f->hp ? f->hp : 1) < 25) score += 15;
    }
    if (IN(move, s_drain) && s->hp < s->maxhp)
        score += (dmg / 2) * 100 / s->maxhp / 2;
    if (md->recoil < 0) {
        int recoil = dmg * (-md->recoil) / 100;
        if (s->ability != ABILITY_ROCK_HEAD && s->ability != ABILITY_MAGIC_GUARD)
            score -= recoil * 100 / s->maxhp / 3;
    }
    if (s->item == ITEM_LIFE_ORB && s->ability != ABILITY_MAGIC_GUARD) score -= 3;
    /* contact into Rough Skin / Iron Barbs / Rocky Helmet */
    if ((md->flags & 1) && (f->ability == ABILITY_ROUGH_SKIN || f->ability == ABILITY_IRON_BARBS ||
                            f->item == ITEM_ROCKY_HELMET))
        score -= 4;
    /* secondary effects with a meaningful chance */
    if (md->inflict && md->inflict_chance >= 10 && !f->status && !(f->vflags & V_SUBSTITUTE))
        score += md->inflict_chance / 10;
    if (md->flinch && moves_first) score += md->flinch / 10;
    if (md->stats[0] && md->stages[0] < 0 && md->stat_chance >= 50) score += 3;
    /* don't waste the substitute-breaking turn if a stronger option exists — handled by ranking */
    (void)foe_best;
    return score;
}

/* can we KO v->foe this turn with a reliable move, and our best expected % of its max HP */
static void ko_info(const AiView *v, int *can_ko_now, int *our_pct)
{
    const AiMon *s = &v->self, *f = &v->foe;
    int i;
    *can_ko_now = 0;
    *our_pct = 0;
    for (i = 0; i < 4; i++) {
        u16 lo, hi;
        int pct;
        if (!usable(s, i) || !ai_move(s->moves[i])->power) continue;
        ai_damage_range(v, s, f, &v->foe_side, s->moves[i], 0, &lo, &hi);
        if (lo >= f->hp && ai_acc_pct(v, s, f, s->moves[i]) >= 90) *can_ko_now = 1;
        pct = exp_damage(v, s, f, &v->foe_side, s->moves[i], 0, 0) * 100 / (f->maxhp ? f->maxhp : 1);
        if (pct > *our_pct) *our_pct = pct;
    }
}

static int is_damaging(u16 mv)
{
    return ai_move(mv)->power || mv == MOVE_SEISMIC_TOSS || mv == MOVE_NIGHT_SHADE || mv == MOVE_SUPER_FANG ||
           mv == MOVE_ENDEAVOR || mv == MOVE_DRAGON_RAGE || mv == MOVE_SONICBOOM;
}

static void choose_doubles(const AiView *v, AiDecision *out);
static void tactical_singles(const AiView *v, AiDecision *out);
static int replacement_value(const AiView *v, const AiMon *c);

int ai_switch_score(const AiView *v, const AiMon *c, const AiMon *f, u16 f_best, int *taken)
{
    int off = 0, def_max = 0, hazard = 0, sc, j;
    for (j = 0; j < 4; j++) {
        int d;
        if (!c->moves[j] || !ai_move(c->moves[j])->power) continue;
        d = exp_damage(v, c, f, &v->foe_side, c->moves[j], 0, 0);
        d = d * 100 / (f->hp ? f->hp : 1);
        if (d > off) off = d;
    }
    if (f_best) {
        u16 lo, hi;
        ai_damage_range(v, f, c, &v->self_side, f_best, 0, &lo, &hi);
        def_max = hi * 100 / (c->maxhp ? c->maxhp : 1);
    }
    for (j = 0; j < 4; j++) {   /* foe may pick its best move against the switch-in */
        u16 lo, hi;
        int p;
        if (!f->moves[j] || !ai_move(f->moves[j])->power) continue;
        ai_damage_range(v, f, c, &v->self_side, f->moves[j], 0, &lo, &hi);
        p = hi * 100 / (c->maxhp ? c->maxhp : 1);
        if (p > def_max) def_max = p;
    }
    if (v->self_side.stealth_rock && c->ability != ABILITY_MAGIC_GUARD) {
        int eff = ai_type_mult16(TYPE_ROCK, c);
        hazard += 12 * eff / 16;
    }
    if (v->self_side.spikes && c->ability != ABILITY_LEVITATE && !has_type(c, TYPE_FLYING))
        hazard += 6 + 4 * v->self_side.spikes;
    def_max += hazard;
    if (taken) *taken = def_max;
    if (off > 100) off = 100;
    sc = off - def_max + (outspeeds(v, c, &v->self_side, f, &v->foe_side) ? 15 : 0);
    if (def_max >= 100 * c->hp / c->maxhp) sc -= 40;
    return sc;
}

/* the switch-in as an option for the mix (strategy.c): the foe's best attack on it, when that is
 * not its best on us (a player who sees the switch coming picks it), and what each of our moves
 * gains if that attack hits us instead: decide.c's danger and set-up rules re-run at its threat */
static void switch_option(const AiView *v, int slot, int score, const s16 raw[4], u16 foe_best, int we_faster,
                          int can_ko_now, int our_pct, AiSwitchOpt *o)
{
    const AiMon *s = &v->self, *f = &v->foe, *c = &v->party[slot];
    int i, top = -1, pct;
    u16 lo, hi, bait = foe_best;
    o->slot = (s8)slot;
    o->score = (s16)score;
    o->bait = 0;
    for (i = 0; i < 4; i++) o->relief[i] = 0;
    if (foe_best) {
        ai_damage_range(v, f, c, &v->self_side, foe_best, 0, &lo, &hi);
        top = hi;
    }
    for (i = 0; i < 4; i++) {
        if (!f->moves[i] || !f->pp[i] || !ai_move(f->moves[i])->power) continue;
        ai_damage_range(v, f, c, &v->self_side, f->moves[i], 0, &lo, &hi);
        if (hi > top) { top = hi; bait = f->moves[i]; }
    }
    if (!bait || bait == foe_best) return;
    o->bait = bait;
    ai_damage_range(v, f, s, &v->self_side, bait, 0, &lo, &hi);
    if (ai_acc_pct(v, f, s, bait) < 60) hi = hi / 2;   /* as best_hit rates it */
    pct = hi * 100 / (s->maxhp ? s->maxhp : 1);
    for (i = 0; i < 4; i++) {
        u16 mv = s->moves[i];
        int sc;
        if (raw[i] <= NEVER / 2) continue;
        sc = is_damaging(mv) ? damaging_move_score(v, i, pct, we_faster, foe_best)
                             : status_move_score(v, mv, pct, we_faster, can_ko_now, our_pct);
        if (sc > NEVER / 2) o->relief[i] = (s16)(sc - raw[i]);
    }
}

void ai_choose_action(const AiView *v, AiDecision *out)
{
    const AiMon *s = &v->self, *f = &v->foe;
    int i, best = NEVER - 1, best_slot = 0, foe_max = 0, foe_max_pct, we_faster, can_ko_now, our_pct;
    int best_sw = NEVER, forced = 0;
    s16 raw[4], base[4];   /* scores before the jitter / before plan.c, for the switch option */
    AiSwitchOpt sw;
    u16 foe_best;
    u32 seed = v->rng;

    out->kind = AI_ACT_MOVE;
    out->move_slot = 0;
    out->switch_slot = 0;
    out->switch_score = NEVER;
    out->target_pos = v->foe_pos;
    for (i = 0; i < 4; i++) out->slot_target[i] = v->foe_pos;
    out->plan.valid = 0;
    out->sw_bait = 0;
    sw.slot = -1;

    if (v->foe2.present || v->ally.present) {
        choose_doubles(v, out);
        return;
    }

    foe_best = best_hit(v, f, s, &v->self_side, &foe_max);
    foe_max_pct = foe_max * 100 / (s->maxhp ? s->maxhp : 1);
    we_faster = outspeeds(v, s, &v->self_side, f, &v->foe_side);
    ko_info(v, &can_ko_now, &our_pct);

    for (i = 0; i < 4; i++) {
        int sc;
        u16 mv = s->moves[i];
        raw[i] = NEVER;
        if (!usable(s, i)) { out->score[i] = NEVER; continue; }
        if (ai_move(mv)->power || mv == MOVE_SEISMIC_TOSS || mv == MOVE_NIGHT_SHADE ||
            mv == MOVE_SUPER_FANG || mv == MOVE_ENDEAVOR || mv == MOVE_DRAGON_RAGE || mv == MOVE_SONICBOOM)
            sc = damaging_move_score(v, i, foe_max_pct, we_faster, foe_best);
        else
            sc = status_move_score(v, mv, foe_max_pct, we_faster, can_ko_now, our_pct);
        raw[i] = sc < -32000 ? -32000 : sc > 32000 ? 32000 : sc;
        if (sc > NEVER / 2) sc += (int)(rng_next(&seed) % 7) - 3;   /* small jitter breaks ties */
        out->score[i] = sc < -32000 ? -32000 : sc > 32000 ? 32000 : sc;
        if (sc > best) { best = sc; best_slot = i; }
    }
    /* trainers: set-up moves and two-turn combos by the KO race they lead to (plan.c); the mixed
     * choice follows the switch check below */
    for (i = 0; i < 4; i++) base[i] = out->score[i];
    if (!v->wild) {
        for (i = 0; i < 4; i++) {
            out->score[i] = (s16)ai_plan_adjust(v, i, base);
            if (out->score[i] > best) { best = out->score[i]; best_slot = i; }
        }
    }

    g_ai_dbg[0] = v->can_switch | (((s->vflags & V_TRAPPED) != 0) << 1) | (v->recent_switch << 2);
    g_ai_dbg[1] = best;
    g_ai_dbg[2] = foe_max_pct;
    g_ai_dbg[3] = we_faster | (can_ko_now << 1);
    g_ai_dbg[4] = v->party_count | (v->self_slot << 8);
    g_ai_dbg[5] = s->hp | (s->maxhp << 16);
    g_ai_dbg[6] = NEVER;
    g_ai_dbg[7] = -1;
    /* consider switching */
    if (v->can_switch && !(s->vflags & V_TRAPPED) && !v->recent_switch) {
        int cur_value = best;
        int bad = best < 20 || (foe_max_pct >= 100 * s->hp / s->maxhp && !we_faster && !can_ko_now)
                  || (s->vflags & V_PERISH && s->status_turns <= 1)
                  || (s->status == ST_TOXIC && s->status_turns >= 4 && best < 50)
                  || (s->stage[s->stat[STAT_ATK] >= s->stat[STAT_SPA] ? STAGE_ATK : STAGE_SPA] <= -2 && best < 60);
        g_ai_dbg[8] = bad;
        if (bad) {
            int slot, best_sw_slot = -1;
            for (slot = 0; slot < v->party_count; slot++) {
                const AiMon *c = &v->party[slot];
                int sc, taken;
                if (slot == v->self_slot || !c->present || !c->hp) continue;
                sc = ai_switch_score(v, c, f, foe_best, &taken);
                if (taken * 100 > 55 * 100 * c->hp / c->maxhp) continue;   /* would be hit too hard coming in */
                if (sc > best_sw) { best_sw = sc; best_sw_slot = slot; }
            }
            g_ai_dbg[6] = best_sw;
            g_ai_dbg[7] = best_sw_slot;
            if (best_sw_slot >= 0) {
                out->switch_score = best_sw;
                switch_option(v, best_sw_slot, best_sw, raw, foe_best, we_faster, can_ko_now, our_pct, &sw);
                for (i = 0; i < 4; i++)   /* plan.c already raised it (often for a quiet foe): count that once */
                    if (out->score[i] != base[i]) {
                        int r = raw[i] + sw.relief[i] - out->score[i];
                        sw.relief[i] = (s16)(r > 0 ? r : 0);
                    }
                out->sw_bait = sw.bait;
                /* our moves are dead and the switch-in is fine: no dilemma, switch */
                forced = cur_value < 10 && best_sw > 15;
            }
        }
    }
    /* trainers: a mixed choice when the best options are close and the player could react
     * (strategy.c); switching out is one of them unless it is forced. Wild mons never have a
     * bench here (can_switch 0); they would keep the fixed rule. */
    if (!v->wild) {
        int pick = ai_mix_choose_sw(v, v->habits, out->score, forced ? 0 : &sw, &seed, &g_ai_mix);
        if (pick >= 0 && pick < 4) best_slot = pick;
        if (pick == AI_ROW_SWITCH) forced = 1;
    } else if (sw.slot >= 0 && best_sw - best >= AI_SW_COST) {
        forced = 1;
    }
    out->move_slot = best_slot;
    if (forced) {
        out->kind = AI_ACT_SWITCH;
        out->switch_slot = sw.slot;
    }
    if (!v->wild && ctr_difficulty >= 2) tactical_singles(v, out);
}

int ai_replacement_score(const AiView *v, int slot)
{
    const AiMon *f = &v->foe, *c = &v->party[slot];
    int off = 0, def_max = 0, j, sc, faster, ace = -1, ace_lv = -1, k;
    if (!c->present || !c->hp) return NEVER;
    for (k = 0; k < v->party_count; k++)
        if (v->party[k].present && v->party[k].hp && v->party[k].level > ace_lv) { ace_lv = v->party[k].level; ace = k; }
    for (j = 0; j < 4; j++) {
        int d;
        if (!c->moves[j] || !ai_move(c->moves[j])->power) continue;
        d = exp_damage(v, c, f, &v->foe_side, c->moves[j], 0, 0) * 100 / (f->hp ? f->hp : 1);
        if (d > off) off = d;
    }
    for (j = 0; j < 4; j++) {
        u16 lo, hi;
        int p;
        if (!f->moves[j] || !ai_move(f->moves[j])->power) continue;
        ai_damage_range(v, f, c, &v->self_side, f->moves[j], 0, &lo, &hi);
        p = hi * 100 / (c->hp ? c->hp : 1);
        if (p > def_max) def_max = p;
    }
    if (v->self_side.stealth_rock && c->ability != ABILITY_MAGIC_GUARD)
        def_max += 12 * ai_type_mult16(TYPE_ROCK, c) / 16 * c->maxhp / (c->hp ? c->hp : 1);
    if (off > 100) off = 100;
    if (def_max > 100) def_max = 100;
    faster = outspeeds(v, c, &v->self_side, f, &v->foe_side);
    sc = off * 2 - def_max + (faster ? 20 : 0);
    if (def_max >= 100 && !(faster && off >= 100)) sc -= 40;   /* likely OHKO'd first */
    if (ctr_difficulty >= 3 && !v->wild) sc += replacement_value(v, c);
    else if (slot == ace) sc -= 15;   /* keep the ace for later unless clearly best */
#ifdef AI_DEBUG
    printf("    repl slot %d species %d off %d def %d -> %d\n", slot, c->species, off, def_max, sc);
#endif
    return sc;
}

int ai_choose_replacement(const AiView *v)
{
    int slot, best = NEVER, best_slot = -1;
    for (slot = 0; slot < v->party_count; slot++) {
        int sc;
        if (slot == v->self_slot) continue;
        sc = ai_replacement_score(v, slot);
        if (sc > best) { best = sc; best_slot = slot; }
    }
    return best_slot;
}

/* ------------------------------------------------------------------ doubles ---
 * Rule 1. Every move is scored against each live foe with the singles scorers on a copy of the
 * view whose `foe` is that target; spread moves (target types 4 and 5) sum over the foes at 3/4
 * damage, and type 4 also hits our partner (friendly fire). The partner's decision this turn
 * (v->plan, stored by the adapter after the first AI mon decides) lets the second mon finish what
 * the first started and leave alone a foe the first already knocks out. */

static AiView s_aim;   /* the view re-aimed at one target (foe2 = the other foe) */

static const AiView *aim(const AiView *v, const AiMon *t, u8 pos, int hp, int scale)
{
    s_aim = *v;
    s_aim.foe = *t;
    s_aim.foe_pos = pos;
    if (t == &v->foe2) {
        s_aim.foe2 = v->foe;
        s_aim.foe2_pos = v->foe_pos;
        s_aim.foe_bench = v->foe2_bench;
        s_aim.foe2_bench = v->foe_bench;
    }
    if (hp > 0 && hp < t->hp) s_aim.foe.hp = hp;
    s_aim.dmg_scale = scale;
    return &s_aim;
}

typedef struct {
    const AiMon *m;
    u8 pos;
    u8 claim;   /* the partner knocks it out: 2 sure (min roll), 1 maybe */
    int hp;     /* HP left after the partner's expected damage */
} Tgt;

static int up(const AiMon *m)
{
    return m->present && m->hp;
}

/* AIM_FOE / AIM_FOE2: which of the view's foes a target is */
static u8 foe_index(const AiView *v, const Tgt *t)
{
    return t->m == &v->foe2 ? AIM_FOE2 : AIM_FOE;
}

static int partner_plan(const AiView *v)
{
    return v->plan.valid && v->plan.kind == AI_ACT_MOVE && up(&v->ally) && v->plan.poke_id == v->ally.poke_id;
}

static int targets(const AiView *v, Tgt *t)
{
    const AiMon *f[2];
    u8 p[2];
    int k, n = 0;
    f[0] = &v->foe; p[0] = v->foe_pos;
    f[1] = &v->foe2; p[1] = v->foe2_pos;
    for (k = 0; k < 2; k++) {
        if (!up(f[k])) continue;
        t[n].m = f[k];
        t[n].pos = p[k];
        t[n].claim = 0;
        t[n].hp = f[k]->hp;
        if (partner_plan(v) && p[k] < 4) {
            if (v->plan.ko_sure & (1 << p[k])) {
                t[n].claim = 2;
            } else {
                int left = f[k]->hp - v->plan.dmg[p[k]];
                if (v->plan.ko_maybe & (1 << p[k])) t[n].claim = 1;
                if (left < f[k]->hp / 4) left = f[k]->hp / 4;   /* the partner may roll low or miss */
                t[n].hp = left > 0 ? left : 1;
            }
        }
        n++;
    }
    return n;
}

/* best max-roll % of def's max HP that atk can take off with one move */
static int hit_pct(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *side)
{
    int mx = 0;
    if (!up(atk)) return 0;
    best_hit(v, atk, def, side, &mx);
    return mx * 100 / (def->maxhp ? def->maxhp : 1);
}

static int mold(const AiMon *a)
{
    return a->ability == ABILITY_MOLD_BREAKER || a->ability == ABILITY_TURBOBLAZE || a->ability == ABILITY_TERAVOLT;
}

/* def soaks the move up with its ability (healed or boosted instead of hurt) */
static int absorbs(const AiView *v, const AiMon *atk, const AiMon *def, u16 mv)
{
    u8 t = ai_move_type(v, atk, mv);
    if (mold(atk)) return 0;
    switch (def->ability) {
    case ABILITY_VOLT_ABSORB: case ABILITY_MOTOR_DRIVE: case ABILITY_LIGHTNINGROD: return t == TYPE_ELECTRIC;
    case ABILITY_WATER_ABSORB: case ABILITY_STORM_DRAIN: case ABILITY_DRY_SKIN: return t == TYPE_WATER;
    case ABILITY_FLASH_FIRE: return t == TYPE_FIRE;
    case ABILITY_SAP_SIPPER: return t == TYPE_GRASS;
    }
    return 0;
}

/* a single-target Electric / Water move is pulled to a Lightning Rod / Storm Drain mon elsewhere */
static int redirected(const AiView *v, u16 mv, u8 tpos)
{
    const AiMon *s = &v->self;
    u8 t = ai_move_type(v, s, mv);
    u16 ab = t == TYPE_ELECTRIC ? ABILITY_LIGHTNINGROD : t == TYPE_WATER ? ABILITY_STORM_DRAIN : 0;
    if (!ab || mold(s)) return 0;
    if (up(&v->foe) && v->foe_pos != tpos && v->foe.ability == ab) return 1;
    if (up(&v->foe2) && v->foe2_pos != tpos && v->foe2.ability == ab) return 1;
    if (up(&v->ally) && v->ally.ability == ab) return 1;
    return 0;
}

static int damp_on_field(const AiView *v)
{
    return v->self.ability == ABILITY_DAMP || (up(&v->foe) && v->foe.ability == ABILITY_DAMP) ||
           (up(&v->foe2) && v->foe2.ability == ABILITY_DAMP) || (up(&v->ally) && v->ally.ability == ABILITY_DAMP);
}

static int can_protect(const AiMon *m)
{
    int i;
    if (m->vflags & V_PROTECTED) return 0;
    for (i = 0; i < 4; i++)
        if ((m->moves[i] == MOVE_PROTECT || m->moves[i] == MOVE_DETECT) && m->pp[i]) return 1;
    return 0;
}

/* points lost by hitting our partner with a type-4 spread move (negative = it helps the partner) */
static int friendly_fire(const AiView *v, u16 mv, int scale)
{
    const AiMon *s = &v->self, *a = &v->ally;
    u16 lo, hi;
    int avg, pen;
    if (!up(a) || a->ability == ABILITY_TELEPATHY) return 0;
    if (partner_plan(v) && (v->plan.move == MOVE_PROTECT || v->plan.move == MOVE_DETECT)) return 0;
    ai_damage_range(v, s, a, &v->self_side, mv, 0, &lo, &hi);
    if (!hi) return absorbs(v, s, a, mv) ? -5 : 0;
    if (scale) {
        lo = lo * scale / 100;
        hi = hi * scale / 100;
    }
    avg = (lo + hi) / 2;
    if (avg > a->hp) avg = a->hp;
    pen = avg * 100 / a->hp;   /* same unit as our damage scores: % of current HP */
    if (lo >= a->hp) pen += 80;
    else if (hi >= a->hp) pen += 40;
    /* a partner that has not chosen yet can still Protect (it gets a bonus for that) */
    if (!v->plan.valid && can_protect(a)) pen /= 2;
    return pen;
}

/* bonus for Protect / Detect when the partner already chose a spread move that would hit us */
static int dodge_partner(const AiView *v)
{
    const AiMon *s = &v->self;
    u16 lo, hi;
    int pct;
    if (!partner_plan(v) || ai_move(v->plan.move)->target != 4 || !is_damaging(v->plan.move)) return 0;
    if (s->ability == ABILITY_TELEPATHY) return 0;
    ai_damage_range(v, &v->ally, s, &v->self_side, v->plan.move, 0, &lo, &hi);
    if (!hi) return 0;
    pct = (lo + hi) / 2 * 3 / 4 * 100 / (s->hp ? s->hp : 1);
    return 30 + (pct > 70 ? 70 : pct);
}

static int helping_hand(const AiView *v, const Tgt *t, int n)
{
    int k, best = 0;
    if (!up(&v->ally)) return NEVER;
    if (partner_plan(v)) {
        if (!is_damaging(v->plan.move)) return NEVER / 10;
        for (k = 0; k < n; k++)
            if (t[k].pos < 4) best += v->plan.dmg[t[k].pos] * 100 / t[k].m->hp;
        return best / 2;   /* +50% on the partner's attack */
    }
    if (v->plan.valid) return NEVER / 10;   /* the partner chose and is not attacking */
    for (k = 0; k < n; k++) {
        int p = hit_pct(v, &v->ally, t[k].m, &v->foe_side) * t[k].m->maxhp / t[k].m->hp;
        if (p > best) best = p;
    }
    return best / 2 - 10;   /* not chosen yet: assume it attacks */
}

static int dbl_damage_vs(const AiView *v, const Tgt *t, int slot, int threat, int scale)
{
    const AiView *w = aim(v, t->m, t->pos, t->hp, scale);
    int sc = damaging_move_score(w, slot, threat, outspeeds(w, &w->self, &w->self_side, &w->foe, &w->foe_side), 0);
    if (sc > 0 && t->claim == 2) sc /= 4;
    else if (sc > 0 && t->claim == 1) sc = sc * 3 / 4;
    return sc;
}

static int inflicts_status(u16 mv);

static int dbl_status_vs(const AiView *v, const Tgt *t, u16 mv, int threat)
{
    const AiView *w = aim(v, t->m, t->pos, 0, 0);
    int ko, pct, sc;
    ko_info(w, &ko, &pct);
    sc = status_move_score(w, mv, threat, outspeeds(w, &w->self, &w->self_side, &w->foe, &w->foe_side), ko, pct);
    if (t->claim == 2 && sc > NEVER / 10) sc = NEVER / 10;   /* it faints before this matters */
    /* the partner puts a status on it this turn: whichever lands second fails */
    if (partner_plan(v) && v->plan.target_pos == t->pos && inflicts_status(mv) && inflicts_status(v->plan.move) &&
        sc > NEVER / 10)
        sc = NEVER / 10;
    return sc;
}

/* what a doubles move is aimed at, for planning and the mixed choice */
enum { SH_ONE = 0,   /* one foe of our choice: per[k] = its score against t[k] */
       SH_FOES,      /* several foes: per[k] = t[k]'s share of the score */
       SH_NONE,      /* self, own side, field: *fixed = the share no foe reply changes */
       SH_ALLY };    /* our partner (Helping Hand, Heal Pulse) */

static int dbl_damaging(const AiView *v, const Tgt *t, int n, int slot, int threat, u8 *tp, int *per, u8 *shape)
{
    u16 mv = v->self.moves[slot];
    const AiMoveData *md = ai_move(mv);
    int k, sc = NEVER;
    int spread = md->target == 4 || md->target == 5;
    int hits = n + (md->target == 4 && up(&v->ally));
    if (spread || md->target == 9) {
        int tot = 0, any = 0;
        *shape = SH_FOES;
        for (k = 0; k < n; k++) {
            int x = dbl_damage_vs(v, &t[k], slot, threat, spread && hits >= 2 ? 75 : 0);
            per[k] = 0;
            if (x > NEVER / 2) {
                tot += x;
                any = 1;
                per[k] = md->target == 9 ? x / n : x;
            } else if (absorbs(v, &v->self, t[k].m, mv)) {
                tot -= 10;
            }
        }
        if (!any) return NEVER;
        sc = md->target == 9 ? tot / n : tot;   /* Outrage / Thrash pick a random foe */
        if (md->target == 4) sc -= friendly_fire(v, mv, hits >= 2 ? 75 : 0);
    } else {
        *shape = SH_ONE;
        for (k = 0; k < n; k++) {
            int x = dbl_damage_vs(v, &t[k], slot, threat, 0);
            if (redirected(v, mv, t[k].pos)) x = NEVER;
            per[k] = x;
            if (x > sc) { sc = x; *tp = t[k].pos; }
        }
    }
    if ((mv == MOVE_EXPLOSION || mv == MOVE_SELFDESTRUCT) && damp_on_field(v)) return NEVER;
    return sc;
}

static int dbl_status(const AiView *v, const Tgt *t, int n, int main_t, int slot, int threat, u8 *tp, int *per,
                      u8 *shape, int *fixed)
{
    u16 mv = v->self.moves[slot];
    const AiMoveData *md = ai_move(mv);
    int k, sc = NEVER;
    if (mv == MOVE_HELPING_HAND) {
        *tp = v->ally_pos;
        *shape = SH_ALLY;
        return helping_hand(v, t, n);
    }
    if (mv == MOVE_HEAL_PULSE) {
        int hp_pct;
        *shape = SH_ALLY;
        if (!up(&v->ally) || (v->ally.vflags & V_HEAL_BLOCK)) return NEVER / 10;
        hp_pct = v->ally.hp * 100 / v->ally.maxhp;
        if (hp_pct >= 55) return NEVER / 10;
        *tp = v->ally_pos;
        return 75 - hp_pct;
    }
    if (md->target == 0 || md->target == 3) {   /* one foe */
        *shape = SH_ONE;
        for (k = 0; k < n; k++) {
            int x = dbl_status_vs(v, &t[k], mv, threat);
            per[k] = x;
            if (x > sc) { sc = x; *tp = t[k].pos; }
        }
        return sc;
    }
    if (md->target == 4 || md->target == 5) {  /* every foe (type 4: the partner too, e.g. Teeter Dance) */
        int tot = 0, any = 0;
        *shape = SH_FOES;
        for (k = 0; k < n; k++) {
            int x = dbl_status_vs(v, &t[k], mv, threat);
            per[k] = 0;
            if (x > NEVER / 2) { tot += x; any = 1; per[k] = x; }
        }
        if (!any) return NEVER;
        if (md->target == 4 && up(&v->ally) && IN(mv, s_conf) && !(v->ally.vflags & V_CONFUSED) &&
            v->ally.ability != ABILITY_OWN_TEMPO)
            tot -= 25;
        return tot;
    }
    /* self / own side / field: judged against the most dangerous foe */
    {
        const AiView *w = aim(v, t[main_t].m, t[main_t].pos, 0, 0);
        int ko, pct;
        *shape = SH_NONE;
        if (md->target == 1) *tp = v->self_pos;   /* ally or self (Acupressure): aim at ourselves */
        ko_info(w, &ko, &pct);
        sc = status_move_score(w, mv, threat, outspeeds(w, &w->self, &w->self_side, &w->foe, &w->foe_side), ko, pct);
        if ((mv == MOVE_PROTECT || mv == MOVE_DETECT) && sc > NEVER / 2) {
            *fixed = dodge_partner(v);   /* dodging the partner's move does not depend on the foes */
            sc += *fixed;
        }
        return sc;
    }
}

static int inflicts_status(u16 mv)
{
    return IN(mv, s_sleep) || IN(mv, s_para) || mv == MOVE_WILL_O_WISP || mv == MOVE_TOXIC ||
           mv == MOVE_POISONPOWDER || mv == MOVE_POISON_GAS;
}

/* the partner's move this turn already does to t what ours would (the same move at it, a major
 * status on it, the same move on the whole foe side or the field) */
static int partner_covers(const AiView *v, u16 mv, const Tgt *t)
{
    u8 tc = ai_move(mv)->target;
    if (!partner_plan(v)) return 0;
    if (inflicts_status(mv) && inflicts_status(v->plan.move) && v->plan.target_pos == t->pos) return 1;
    if (v->plan.move != mv) return 0;
    if (tc == 0 || tc == 3) return v->plan.target_pos == t->pos;
    return tc == 4 || tc == 5 || tc == 10 || tc == 11;
}

/* set-up moves and two-turn combos (plan.c) by the KO race against each target: the target at
 * its HP after the partner's expected hit, both foes' hits on us; not against a foe the partner
 * knocks out, at 3/4 against one it may knock out. Only ever raises a score. */
static void dbl_plan(const AiView *v, const Tgt *t, int n, int slot, const s16 *base, int *per, u8 shape,
                     AiDecision *out)
{
    u16 mv = v->self.moves[slot];
    int k, best = 0, best_k = -1;
    for (k = 0; k < n; k++) {
        s16 sc[4];
        int pv, j;
        /* (Sleep Talk while asleep does not depend on the target) */
        if ((t[k].claim == 2 && mv != MOVE_SLEEP_TALK) || partner_covers(v, mv, &t[k])) continue;
        if (shape == SH_ONE && per[k] <= NEVER / 2) continue;   /* it cannot work on this one */
        for (j = 0; j < 4; j++) sc[j] = base[j];
        if (shape == SH_ONE) sc[slot] = (s16)per[k];
        aim(v, t[k].m, t[k].pos, t[k].hp, 0);
        /* the other foe faints to the partner this turn and nobody replaces it: only this one hits back */
        if (n == 2 && t[1 - k].claim == 2 && !(t[1 - k].m == &v->foe2 ? v->foe2_bench : v->foe_bench))
            s_aim.foe2.present = 0;
        pv = ai_plan_value(&s_aim, slot, sc);
        if (t[k].claim == 1) pv = pv * 3 / 4;
        if (shape == SH_ONE) {
            if (pv > per[k]) per[k] = pv;
        } else if (pv > best) {
            best = pv;
            best_k = k;
        }
    }
    if (shape == SH_ONE) {
        int sc = NEVER;
        for (k = 0; k < n; k++)
            if (per[k] > sc) { sc = per[k]; out->slot_target[slot] = t[k].pos; }
        out->score[slot] = (s16)sc;
    } else if (best_k >= 0 && best > out->score[slot]) {
        out->score[slot] = (s16)best;
        if (shape == SH_FOES)   /* its value now comes from that target */
            for (k = 0; k < n; k++) per[k] = k == best_k ? best : 0;
    }
}

/* what our chosen move should do, for the partner deciding after us */
static void plan_hits(const AiView *v, AiPlan *p, const Tgt *t, int n)
{
    const AiMon *s = &v->self;
    u16 mv = p->move;
    const AiMoveData *md = ai_move(mv);
    int k, spread = md->target == 4 || md->target == 5;
    int hits = n + (md->target == 4 && up(&v->ally));
    if (p->kind != AI_ACT_MOVE || !mv || !is_damaging(mv) || md->target == 9) return;
    for (k = 0; k < n; k++) {
        const AiView *w;
        u16 lo, hi;
        int d;
        if (t[k].pos >= 4 || (!spread && t[k].pos != p->target_pos)) continue;
        w = aim(v, t[k].m, t[k].pos, 0, spread && hits >= 2 ? 75 : 0);
        d = exp_damage(w, s, &w->foe, &w->foe_side, mv, &lo, &hi);
        p->dmg[t[k].pos] = d;
        if (lo >= t[k].m->hp && ai_acc_pct(w, s, &w->foe, mv) >= 90) p->ko_sure |= 1 << t[k].pos;
        else if (hi >= t[k].m->hp) p->ko_maybe |= 1 << t[k].pos;
    }
}

static void fill_plan(const AiView *v, AiDecision *out, const Tgt *t, int n)
{
    out->plan = (AiPlan){.valid=1, .kind=out->kind, .poke_id=v->self.poke_id,
                        .move=out->kind == AI_ACT_MOVE ? v->self.moves[out->move_slot] : 0,
                        .target_pos=out->target_pos};
    plan_hits(v, &out->plan, t, n);
}

/* Generate all move/target rows for one partner without selecting a pair yet. */
static void rank_doubles(const AiView *v, AiDecision *out, AiMixDbl *mix)
{
    const AiMon *s = &v->self;
    Tgt t[2];
    int n = targets(v, t), i, k, best = NEVER - 1, best_slot = 0, main_t = 0;
    int threat, h1, h2, per[4][2], fixed[4];
    u8 shape[4];
    u32 seed = v->rng;

    if (!n) {   /* nothing to aim at (the adapter never asks then): first usable move */
        for (i = 0; i < 4; i++) out->score[i] = usable(s, i) ? 0 : NEVER;
        for (i = 0; i < 4 && !usable(s, i); i++) ;
        out->move_slot = i < 4 ? i : 0;
        return;
    }
    /* both foes may attack us this turn */
    h1 = hit_pct(v, &v->foe, s, &v->self_side);
    h2 = hit_pct(v, &v->foe2, s, &v->self_side);
    threat = h1 + h2;
    if (n == 2 && h2 > h1) main_t = 1;

    for (i = 0; i < 4; i++) {
        u16 mv = s->moves[i];
        int sc, jit = 0;
        u8 tp = t[main_t].pos;
        per[i][0] = per[i][1] = NEVER;
        shape[i] = SH_NONE;
        fixed[i] = 0;
        if (!usable(s, i)) {
            out->score[i] = NEVER;
            out->slot_target[i] = tp;
            continue;
        }
        if (is_damaging(mv))
            sc = dbl_damaging(v, t, n, i, threat, &tp, per[i], &shape[i]);
        else
            sc = dbl_status(v, t, n, main_t, i, threat, &tp, per[i], &shape[i], &fixed[i]);
        if (sc > NEVER / 2) {
            jit = (int)(rng_next(&seed) % 7) - 3;
            sc += jit;
        }
        if (shape[i] == SH_ONE)   /* the same tie-breaker for every target */
            for (k = 0; k < n; k++)
                if (per[i][k] > NEVER / 2) per[i][k] += jit;
        out->score[i] = sc < -32000 ? -32000 : sc > 32000 ? 32000 : sc;
        out->slot_target[i] = tp;
    }
    /* trainers: set-up moves and two-turn combos by the KO race they lead to (plan.c) */
    if (!v->wild) {
        s16 base[4];
        for (i = 0; i < 4; i++) base[i] = out->score[i];
        for (i = 0; i < 4; i++)
            if (base[i] > NEVER / 2 && ai_plan_move(s->moves[i]))
                dbl_plan(v, t, n, i, base, per[i], shape[i], out);
    }
    for (i = 0; i < 4; i++)
        if (out->score[i] > best) { best = out->score[i]; best_slot = i; }
    out->move_slot = best_slot;
    out->target_pos = out->slot_target[best_slot];

    /* trainers: a mixed choice over (move, target) when the best options are close and the foes
     * could react (strategy.c) */
    if (!v->wild) {
        AiMixCand c[AI_MIX_MAX];
        int nc = 0, pick;
        for (i = 0; i < 4; i++) {
            AiMixCand *x;
            if (out->score[i] <= NEVER / 2) continue;
            if (shape[i] == SH_ONE) {   /* one option per target */
                for (k = 0; k < n; k++) {
                    if (per[i][k] <= NEVER / 2) continue;
                    x = &c[nc++];
                    x->slot = (u8)i;
                    x->aim = foe_index(v, &t[k]);
                    x->stay = (s16)per[i][k];
                }
                continue;
            }
            x = &c[nc++];
            x->slot = (u8)i;
            x->aim = shape[i] == SH_FOES ? AIM_FOES : AIM_NONE;
            x->stay = out->score[i];
            x->part[0] = x->part[1] = 0;
            if (shape[i] == SH_FOES)
                for (k = 0; k < n; k++) x->part[foe_index(v, &t[k])] = (s16)per[i][k];
            x->fixed = (s16)(shape[i] == SH_ALLY ? out->score[i] : fixed[i]);
        }
        pick = ai_mix_choose_dbl(v, v->habits, c, nc, &seed, mix);
        if (pick >= 0) {
            out->move_slot = c[pick].slot;
            out->target_pos = c[pick].aim == AIM_FOE ? v->foe_pos : c[pick].aim == AIM_FOE2 ? v->foe2_pos :
                              out->slot_target[c[pick].slot];
        }
        g_ai_dbg[8] = 0x100 | mix->gated | (nc << 4);
    } else {
        g_ai_dbg[8] = 0;
    }
}

#include "tactics.inc"

static void choose_doubles(const AiView *v, AiDecision *out)
{
    const AiMon *s = &v->self;
    Tgt t[2];
    int n = targets(v, t);
    rank_doubles(v, out, &g_ai_mixd);
    if (!n) return;
    fill_plan(v, out, t, n);
    if (!v->wild && ctr_difficulty >= 2) tactical_doubles(v, out, t, n);

    g_ai_dbg[0] = 0x10 | (n << 8) | (up(&v->ally) << 12) | (partner_plan(v) << 13);
    g_ai_dbg[1] = out->score[out->move_slot];
    g_ai_dbg[2] = hit_pct(v, &v->foe, &v->self, &v->self_side) + hit_pct(v, &v->foe2, &v->self, &v->self_side);
    g_ai_dbg[3] = out->target_pos | (out->move_slot << 4);
    g_ai_dbg[4] = v->party_count | (v->self_slot << 8);
    g_ai_dbg[5] = s->hp | (s->maxhp << 16);
    g_ai_dbg[6] = out->plan.ko_sure | (out->plan.ko_maybe << 8);
    g_ai_dbg[7] = t[0].claim | (n > 1 ? t[1].claim << 4 : 0);
}

/* ---------------------------------------------------------------------- wild ---
 * A wild mon has no trainer: it acts on temperament. Its nature sets how much it leans toward
 * attacking, looking after itself or hindering the foe, with a second table once its HP is at
 * half or below (the Battle Palace tables of Emerald / Platinum). Its characteristic (highest IV)
 * adds a quirk, and level plus characteristic set how often it picks the best move of the chosen
 * group instead of any move from it. */

/* {attack, defend} % with HP > 1/2, then with HP <= 1/2; support is the rest */
static const u8 s_palace[25][4] = {
    {61,  7, 61,  7},   /* Hardy */
    {20, 25, 84,  8},   /* Lonely */
    {70, 15, 32, 60},   /* Brave */
    {38, 31, 70, 15},   /* Adamant */
    {20, 70, 70, 22},   /* Naughty */
    {30, 20, 32, 58},   /* Bold */
    {56, 22, 56, 22},   /* Docile */
    {25, 15, 75, 15},   /* Relaxed */
    {69,  6, 28, 55},   /* Impish */
    {35, 10, 29,  6},   /* Lax */
    {62, 10, 30, 20},   /* Timid */
    {58, 37, 88,  6},   /* Hasty */
    {34, 11, 29, 11},   /* Serious */
    {35,  5, 35, 60},   /* Jolly */
    {56, 22, 56, 22},   /* Naive */
    {35, 45, 34, 60},   /* Modest */
    {44, 50, 34,  6},   /* Mild */
    {56, 22, 56, 22},   /* Quiet */
    {30, 58, 30, 58},   /* Bashful */
    {30, 13, 27,  6},   /* Rash */
    {40, 50, 25, 62},   /* Calm */
    {18, 70, 90,  5},   /* Gentle */
    {88,  6, 22, 20},   /* Sassy */
    {42, 50, 42,  5},   /* Careful */
    {56, 22, 56, 22},   /* Quirky */
};

enum { TR_HP = 0, TR_ATK, TR_DEF, TR_SPE, TR_SPA, TR_SPD };

int ai_wild_class(u16 mv)
{
    const AiMoveData *md = ai_move(mv);
    if (is_damaging(mv)) return WILD_ATTACK;
    /* user, user's side, user's party, ally-or-self: looking after itself */
    if (md->target == 7 || md->target == 12 || md->target == 6 || md->target == 1) return WILD_DEFEND;
    return WILD_SUPPORT;
}

void ai_wild_leanings(const AiView *v, int w[3])
{
    const AiMon *s = &v->self;
    int low = s->hp * 2 <= s->maxhp, stat = v->trait / 5, sub = v->trait % 5;
    const u8 *p = s_palace[v->nature < 25 ? v->nature : 0];
    w[WILD_ATTACK] = p[low * 2];
    w[WILD_DEFEND] = p[low * 2 + 1];
    w[WILD_SUPPORT] = 100 - w[WILD_ATTACK] - w[WILD_DEFEND];
    switch (stat) {
    case TR_ATK:   /* proud of its power / likes to fight / quick tempered */
        w[WILD_ATTACK] += 15;
        if (low && (sub == 2 || sub == 4)) w[WILD_ATTACK] += 10;
        break;
    case TR_DEF:   /* sturdy body / capable of taking hits */
        w[WILD_DEFEND] += 15;
        break;
    case TR_SPE:   /* likes to run / alert to sounds / quick to flee: skittish when hurt */
        if (low) w[WILD_DEFEND] += sub == 4 ? 30 : 15;
        break;
    case TR_SPA:   /* curious / mischievous / cunning */
        w[WILD_SUPPORT] += sub == 1 ? 20 : 5;
        break;
    case TR_SPD:   /* strong willed / strongly defiant / hates to lose: fights back when hurt */
        if (low) w[WILD_ATTACK] += (sub == 2 || sub == 3) ? 25 : 15;
        break;
    default:       /* HP: loves to eat / takes siestas / likes to relax */
        w[WILD_DEFEND] += 10;
        break;
    }
}

int ai_wild_cleverness(const AiView *v)
{
    int stat = v->trait / 5, sub = v->trait % 5;
    int c = 20 + v->self.level / 2;
    if (stat == TR_SPA) c += sub == 2 ? 35 : 25;             /* "Thoroughly cunning" most of all */
    if (stat == TR_HP) c -= sub == 2 ? 20 : 10;              /* "Nods off a lot" */
    if (stat == TR_SPE && (sub == 2 || sub == 3)) c -= 15;   /* "Impetuous and silly", "Somewhat of a clown" */
    return c < 5 ? 5 : c > 90 ? 90 : c;
}

static int stubborn(const AiView *v)
{
    /* "Highly persistent", "Strong willed", "Somewhat stubborn" */
    return v->trait == TR_DEF * 5 + 2 || v->trait == TR_SPD * 5 + 0 || v->trait == TR_SPD * 5 + 4;
}

/* best-scoring usable move that can work, of one group (cls < 0: any group); -1 if none */
static int best_in(const AiView *v, const AiDecision *d, int cls)
{
    int i, best = NEVER / 2, slot = -1;
    for (i = 0; i < 4; i++)
        if (usable(&v->self, i) && (cls < 0 || ai_wild_class(v->self.moves[i]) == cls) && d->score[i] > best) {
            best = d->score[i];
            slot = i;
        }
    return slot;
}

void ai_choose_wild(const AiView *v, AiDecision *out)
{
    const AiMon *s = &v->self;
    int w[3], have[3] = {0, 0, 0}, i, cls, total, r, clever, pick = -1, n = 0;
    u32 seed = v->rng ^ 0x9E3779B9u;   /* separate stream from the scorer's jitter */
    const AiMoveData *md;

    ai_choose_action(v, out);   /* what would be smart; can_switch is 0 for wild mons */
    out->kind = AI_ACT_MOVE;
    for (i = 0; i < 4; i++)
        if (usable(s, i)) { have[ai_wild_class(s->moves[i])]++; n++; }
    if (!n) return;

    ai_wild_leanings(v, w);
    clever = ai_wild_cleverness(v);
    for (i = 0, total = 0; i < 3; i++) {
        if (!have[i]) w[i] = 0;
        total += w[i];
    }
    if (total <= 0) {   /* it leans only toward groups it has no move for */
        for (i = 0; i < 3; i++) w[i] = have[i] ? 1 : 0;
        total = w[0] + w[1] + w[2];
    }
    r = (int)(rng_next(&seed) % (u32)total);
    for (cls = 0; cls < 2 && r >= w[cls]; cls++) r -= w[cls];

    /* a stubborn mon keeps using what it used last */
    if (stubborn(v) && s->last_move && (rng_next(&seed) & 1)) {
        for (i = 0; i < 4; i++)
            if (s->moves[i] == s->last_move && usable(s, i) && ai_wild_class(s->moves[i]) == cls &&
                out->score[i] > NEVER / 2)
                pick = i;
    }
    if (pick < 0 && (int)(rng_next(&seed) % 100) < clever)
        pick = best_in(v, out, cls);   /* knows what works */
    if (pick < 0) {
        int k = (int)(rng_next(&seed) % (u32)have[cls]);
        for (i = 0; i < 4; i++)
            if (usable(s, i) && ai_wild_class(s->moves[i]) == cls && k-- == 0) pick = i;
    }
    /* a move that cannot work (immune target, already statused ...) is usually noticed */
    if (out->score[pick] <= NEVER / 2 && (int)(rng_next(&seed) % 100) < clever + 30) {
        int alt = best_in(v, out, cls);
        if (alt < 0) alt = best_in(v, out, -1);
        if (alt >= 0) pick = alt;
    }
    out->move_slot = pick;
    out->target_pos = out->slot_target[pick];

    /* doubles: which foe a single-target move goes at */
    md = ai_move(s->moves[pick]);
    if (up(&v->foe2) && (md->target == 0 || md->target == 3)) {
        int aggressive = w[WILD_ATTACK] >= 50 || v->trait / 5 == TR_ATK;
        if (v->grudge_pos != 0xFF && (v->grudge_pos == v->foe_pos || v->grudge_pos == v->foe2_pos) &&
            (int)(rng_next(&seed) % 100) < (aggressive ? 70 : 35))
            out->target_pos = v->grudge_pos;   /* hits back at whoever hit it */
        else if ((int)(rng_next(&seed) % 100) >= clever)
            out->target_pos = (rng_next(&seed) & 1) ? v->foe2_pos : v->foe_pos;
    }
    g_ai_dbg[6] = v->nature | (v->trait << 8) | (clever << 16);
    g_ai_dbg[7] = cls | (pick << 4) | (w[WILD_ATTACK] << 8) | (w[WILD_DEFEND] << 16) | (w[WILD_SUPPORT] << 24);
    g_ai_dbg[8] = 0x30 | (out->target_pos << 8);
}
