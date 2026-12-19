/* Gen 5 damage calculation (after Showdown's gen5 mod), integer only. */
#include "ai.h"

/* CHART[atk][def]: 0 immune, 1 half, 2 neutral, 4 double */
static const u8 s_chart[17][17] = {
/*            Nor Fig Fly Poi Gro Roc Bug Gho Ste Fir Wat Gra Ele Psy Ice Dra Dar */
/* Normal */ {2,  2,  2,  2,  2,  1,  2,  0,  1,  2,  2,  2,  2,  2,  2,  2,  2},
/* Fight  */ {4,  2,  1,  1,  2,  4,  1,  0,  4,  2,  2,  2,  2,  1,  4,  2,  4},
/* Flying */ {2,  4,  2,  2,  2,  1,  4,  2,  1,  2,  2,  4,  1,  2,  2,  2,  2},
/* Poison */ {2,  2,  2,  1,  1,  1,  2,  1,  0,  2,  2,  4,  2,  2,  2,  2,  2},
/* Ground */ {2,  2,  0,  4,  2,  4,  1,  2,  4,  4,  2,  1,  4,  2,  2,  2,  2},
/* Rock   */ {2,  1,  4,  2,  1,  2,  4,  2,  1,  4,  2,  2,  2,  2,  4,  2,  2},
/* Bug    */ {2,  1,  1,  1,  2,  2,  2,  1,  1,  1,  2,  4,  2,  4,  2,  2,  4},
/* Ghost  */ {0,  2,  2,  2,  2,  2,  2,  4,  1,  2,  2,  2,  2,  4,  2,  2,  1},
/* Steel  */ {2,  2,  2,  2,  2,  4,  2,  2,  1,  1,  1,  2,  1,  2,  4,  2,  2},
/* Fire   */ {2,  2,  2,  2,  2,  1,  4,  2,  4,  1,  1,  4,  2,  2,  4,  1,  2},
/* Water  */ {2,  2,  2,  2,  4,  4,  2,  2,  2,  4,  1,  1,  2,  2,  2,  1,  2},
/* Grass  */ {2,  2,  1,  1,  4,  4,  1,  2,  1,  1,  4,  1,  2,  2,  2,  1,  2},
/* Elec   */ {2,  2,  4,  2,  0,  2,  2,  2,  2,  2,  4,  1,  1,  2,  2,  1,  2},
/* Psychic*/ {2,  4,  2,  4,  2,  2,  2,  2,  1,  2,  2,  2,  2,  1,  2,  2,  0},
/* Ice    */ {2,  2,  4,  2,  4,  2,  2,  2,  1,  1,  1,  4,  2,  2,  1,  4,  2},
/* Dragon */ {2,  2,  2,  2,  2,  2,  2,  2,  1,  2,  2,  2,  2,  2,  2,  4,  2},
/* Dark   */ {2,  1,  2,  2,  2,  2,  2,  4,  1,  2,  2,  2,  2,  4,  2,  2,  1},
};

/* Q12 multiply with Gen 5 rounding: round half down */
static u32 mod12(u32 value, u32 mod)
{
    return (value * mod + 2047) >> 12;
}

static u32 chain12(u32 a, u32 b)
{
    return (a * b + 2048) >> 12;
}

static int stage_apply(int stat, int stage)
{
    if (stage > 6) stage = 6;
    if (stage < -6) stage = -6;
    if (stage >= 0)
        return stat * (2 + stage) / 2;
    return stat * 2 / (2 - stage);
}

static int has_type(const AiMon *m, u8 t)
{
    return m->types[0] == t || m->types[1] == t;
}

int ai_type_mult16(u8 atk_type, const AiMon *def)
{
    int m = 16;
    m = m * s_chart[atk_type][def->types[0]] / 2;
    if (def->types[1] != def->types[0])
        m = m * s_chart[atk_type][def->types[1]] / 2;
    return m;
}

static int no_weather(const AiMon *m)
{
    return m->present && (m->ability == ABILITY_CLOUD_NINE || m->ability == ABILITY_AIR_LOCK);
}

static int weather_active(const AiView *v)
{
    if (v->self.ability == ABILITY_CLOUD_NINE || v->self.ability == ABILITY_AIR_LOCK ||
        v->foe.ability == ABILITY_CLOUD_NINE || v->foe.ability == ABILITY_AIR_LOCK ||
        no_weather(&v->foe2) || no_weather(&v->ally))
        return WEATHER_NONE;
    return v->weather;
}

static int grounded(const AiView *v, const AiMon *m)
{
    if (v->gravity) return 1;
    if (m->item == ITEM_IRON_BALL) return 1;
    if (has_type(m, TYPE_FLYING) || m->ability == ABILITY_LEVITATE) return 0;
    return 1;
}

u8 ai_move_type(const AiView *v, const AiMon *atk, u16 move)
{
    const AiMoveData *md = ai_move(move);
    if (atk->ability == ABILITY_NORMALIZE)
        return TYPE_NORMAL;
    if (move == MOVE_WEATHER_BALL) {
        switch (weather_active(v)) {
        case WEATHER_SUN: return TYPE_FIRE;
        case WEATHER_RAIN: return TYPE_WATER;
        case WEATHER_HAIL: return TYPE_ICE;
        case WEATHER_SAND: return TYPE_ROCK;
        }
    }
    if (move == MOVE_JUDGMENT || move == MOVE_TECHNO_BLAST)
        return md->type;  /* plates/drives are not given to trainers */
    return md->type;
}

/* abilities that make a move do nothing (attacker without Mold Breaker) */
int ai_is_immune(const AiView *v, const AiMon *atk, const AiMon *def, u16 move)
{
    const AiMoveData *md = ai_move(move);
    u8 t = ai_move_type(v, atk, move);
    int mold = atk->ability == ABILITY_MOLD_BREAKER || atk->ability == ABILITY_TURBOBLAZE ||
               atk->ability == ABILITY_TERAVOLT;
    if (md->category != CAT_STATUS || md->power) {
        if (ai_type_mult16(t, def) == 0) {
            if (!(atk->ability == ABILITY_SCRAPPY && (t == TYPE_NORMAL || t == TYPE_FIGHTING)))
                return 1;
        }
        if (t == TYPE_GROUND && !grounded(v, def) && !mold)
            return 1;
    }
    if (mold)
        return 0;
    switch (def->ability) {
    case ABILITY_VOLT_ABSORB: case ABILITY_MOTOR_DRIVE: case ABILITY_LIGHTNINGROD:
        return t == TYPE_ELECTRIC;
    case ABILITY_WATER_ABSORB: case ABILITY_STORM_DRAIN: case ABILITY_DRY_SKIN:
        return t == TYPE_WATER;
    case ABILITY_FLASH_FIRE:
        return t == TYPE_FIRE;
    case ABILITY_SAP_SIPPER:
        return t == TYPE_GRASS;
    case ABILITY_WONDER_GUARD:
        return md->category != CAT_STATUS && ai_type_mult16(t, def) <= 16;
    }
    return 0;
}

int ai_effective_speed(const AiView *v, const AiMon *m, const AiSide *side)
{
    int s = stage_apply(m->stat[STAT_SPE], m->stage[STAGE_SPE]);
    int w = weather_active(v);
    if (m->item == ITEM_CHOICE_SCARF) s = s * 3 / 2;
    if (m->item == ITEM_IRON_BALL || m->item == ITEM_MACHO_BRACE || m->item == ITEM_POWER_ANKLET ||
        m->item == ITEM_POWER_BAND || m->item == ITEM_POWER_BELT || m->item == ITEM_POWER_BRACER ||
        m->item == ITEM_POWER_LENS || m->item == ITEM_POWER_WEIGHT)
        s /= 2;
    if ((m->ability == ABILITY_SWIFT_SWIM && w == WEATHER_RAIN) ||
        (m->ability == ABILITY_CHLOROPHYLL && w == WEATHER_SUN) ||
        (m->ability == ABILITY_SAND_RUSH && w == WEATHER_SAND))
        s *= 2;
    if (m->ability == ABILITY_QUICK_FEET && m->status != ST_NONE)
        s = s * 3 / 2;
    else if (m->status == ST_PARALYSIS)
        s /= 4;
    if (m->ability == ABILITY_UNBURDEN && m->item == 0 && m->turns_out > 0)
        s *= 2;
    if (side && side->tailwind)
        s *= 2;
    if (m->ability == ABILITY_SLOW_START && m->turns_out < 5)
        s /= 2;
    return s;
}

static int variable_power(const AiView *v, const AiMon *atk, const AiMon *def, u16 move, int power)
{
    switch (move) {
    case MOVE_ERUPTION: case MOVE_WATER_SPOUT:
        return 150 * atk->hp / (atk->maxhp ? atk->maxhp : 1) ?: 1;
    case MOVE_WRING_OUT: case MOVE_CRUSH_GRIP:
        return 120 * def->hp / (def->maxhp ? def->maxhp : 1) + 1;
    case MOVE_FLAIL: case MOVE_REVERSAL: {
        int p = 48 * atk->hp / (atk->maxhp ? atk->maxhp : 1);
        return p <= 1 ? 200 : p <= 4 ? 150 : p <= 9 ? 100 : p <= 16 ? 80 : p <= 32 ? 40 : 20;
    }
    case MOVE_GYRO_BALL: {
        int a = ai_effective_speed(v, atk, 0), d = ai_effective_speed(v, def, 0);
        int p = 25 * d / (a ? a : 1) + 1;
        return p > 150 ? 150 : p;
    }
    case MOVE_ELECTRO_BALL: {
        int a = ai_effective_speed(v, atk, 0), d = ai_effective_speed(v, def, 0);
        int r = d ? a / d : 4;
        return r >= 4 ? 150 : r == 3 ? 120 : r == 2 ? 80 : r == 1 ? 60 : 40;
    }
    case MOVE_LOW_KICK: case MOVE_GRASS_KNOT: case MOVE_HEAT_CRASH: case MOVE_HEAVY_SLAM:
        return 60;  /* weight not modelled */
    case MOVE_RETURN: return 102;
    case MOVE_FRUSTRATION: return 1;
    case MOVE_MAGNITUDE: return 71;
    case MOVE_PRESENT: return 40;
    case MOVE_HIDDEN_POWER: return 60;
    case MOVE_TRUMP_CARD: return 60;
    case MOVE_PUNISHMENT: {
        int b = 0, i;
        for (i = 0; i < STAGE_COUNT; i++) if (def->stage[i] > 0) b += def->stage[i];
        b = 60 + 20 * b;
        return b > 200 ? 200 : b;
    }
    case MOVE_STORED_POWER: {
        int b = 0, i;
        for (i = 0; i < STAGE_COUNT; i++) if (atk->stage[i] > 0) b += atk->stage[i];
        return 20 + 20 * b;
    }
    case MOVE_FACADE: return atk->status != ST_NONE ? power * 2 : power;
    case MOVE_HEX: return def->status != ST_NONE ? power * 2 : power;
    case MOVE_VENOSHOCK: return (def->status == ST_POISON || def->status == ST_TOXIC) ? power * 2 : power;
    case MOVE_BRINE: return def->hp * 2 <= def->maxhp ? power * 2 : power;
    case MOVE_ACROBATICS: return atk->item == 0 ? power * 2 : power;
    case MOVE_WEATHER_BALL: return weather_active(v) ? power * 2 : power;
    case MOVE_SOLARBEAM: {
        int w = weather_active(v);
        return (w == WEATHER_RAIN || w == WEATHER_SAND || w == WEATHER_HAIL) ? power / 2 : power;
    }
    case MOVE_SMELLINGSALT: return def->status == ST_PARALYSIS ? power * 2 : power;
    case MOVE_WAKE_UP_SLAP: return def->status == ST_SLEEP ? power * 2 : power;
    case MOVE_PAYBACK: case MOVE_AVALANCHE: case MOVE_REVENGE: case MOVE_ASSURANCE:
        return power;
    }
    return power;
}

static u32 basepower_mod(const AiView *v, const AiMon *atk, const AiMon *def, u16 move, u8 type,
                         int power, const AiMoveData *md)
{
    u32 m = 4096;
    (void)v; (void)def;
    if (atk->ability == ABILITY_TECHNICIAN && power <= 60) m = chain12(m, 6144);
    if (atk->ability == ABILITY_RECKLESS && md->recoil < 0) m = chain12(m, 4915);
    if (atk->ability == ABILITY_SHEER_FORCE && md->inflict_chance) m = chain12(m, 5325);
    if (atk->ability == ABILITY_SAND_FORCE && weather_active(v) == WEATHER_SAND &&
        (type == TYPE_ROCK || type == TYPE_GROUND || type == TYPE_STEEL))
        m = chain12(m, 5325);
    switch (atk->item) {
    case ITEM_MUSCLE_BAND: if (md->category == CAT_PHYSICAL) m = chain12(m, 4505); break;
    case ITEM_WISE_GLASSES: if (md->category == CAT_SPECIAL) m = chain12(m, 4505); break;
    case ITEM_SILK_SCARF: if (type == TYPE_NORMAL) m = chain12(m, 4915); break;
    case ITEM_BLACK_BELT: if (type == TYPE_FIGHTING) m = chain12(m, 4915); break;
    case ITEM_SHARP_BEAK: if (type == TYPE_FLYING) m = chain12(m, 4915); break;
    case ITEM_POISON_BARB: if (type == TYPE_POISON) m = chain12(m, 4915); break;
    case ITEM_SOFT_SAND: if (type == TYPE_GROUND) m = chain12(m, 4915); break;
    case ITEM_HARD_STONE: if (type == TYPE_ROCK) m = chain12(m, 4915); break;
    case ITEM_SILVERPOWDER: if (type == TYPE_BUG) m = chain12(m, 4915); break;
    case ITEM_SPELL_TAG: if (type == TYPE_GHOST) m = chain12(m, 4915); break;
    case ITEM_METAL_COAT: if (type == TYPE_STEEL) m = chain12(m, 4915); break;
    case ITEM_CHARCOAL: if (type == TYPE_FIRE) m = chain12(m, 4915); break;
    case ITEM_MYSTIC_WATER: if (type == TYPE_WATER) m = chain12(m, 4915); break;
    case ITEM_MIRACLE_SEED: if (type == TYPE_GRASS) m = chain12(m, 4915); break;
    case ITEM_MAGNET: if (type == TYPE_ELECTRIC) m = chain12(m, 4915); break;
    case ITEM_TWISTEDSPOON: if (type == TYPE_PSYCHIC) m = chain12(m, 4915); break;
    case ITEM_NEVERMELTICE: if (type == TYPE_ICE) m = chain12(m, 4915); break;
    case ITEM_DRAGON_FANG: if (type == TYPE_DRAGON) m = chain12(m, 4915); break;
    case ITEM_BLACKGLASSES: if (type == TYPE_DARK) m = chain12(m, 4915); break;
    }
    (void)move;
    return m;
}

void ai_damage_range(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *def_side,
                     u16 move, int crit, u16 *out_min, u16 *out_max)
{
    const AiMoveData *md = ai_move(move);
    u8 type;
    int power, physical, a, d, w, eff, hits_min, hits_max;
    u32 base, mod;
    *out_min = *out_max = 0;
    if (!move || !md)
        return;
    if (ai_is_immune(v, atk, def, move))
        return;
    /* fixed damage */
    switch (move) {
    case MOVE_SEISMIC_TOSS: case MOVE_NIGHT_SHADE:
        *out_min = *out_max = atk->level; return;
    case MOVE_DRAGON_RAGE: *out_min = *out_max = 40; return;
    case MOVE_SONICBOOM: *out_min = *out_max = 20; return;
    case MOVE_SUPER_FANG: *out_min = *out_max = def->hp / 2 ? def->hp / 2 : 1; return;
    case MOVE_PSYWAVE: *out_min = atk->level / 2; *out_max = atk->level * 3 / 2; return;
    case MOVE_ENDEAVOR:
        *out_min = *out_max = def->hp > atk->hp ? def->hp - atk->hp : 0; return;
    case MOVE_FINAL_GAMBIT: *out_min = *out_max = atk->hp; return;
    case MOVE_FISSURE: case MOVE_GUILLOTINE: case MOVE_HORN_DRILL: case MOVE_SHEER_COLD:
        if (def->level > atk->level || def->ability == ABILITY_STURDY) return;
        *out_min = *out_max = def->hp; return;
    case MOVE_COUNTER: case MOVE_MIRROR_COAT: case MOVE_METAL_BURST: case MOVE_BIDE:
        return;  /* reactive: scored elsewhere */
    }
    if (md->category == CAT_STATUS || md->power == 0)
        return;
    {
        /* the engine's own simulator knows every ability/item hook: prefer it for active mons */
        int sim = ai_sim_damage(v, atk, def, move);
        if (sim > 0) {
            u32 lo = sim, hi = (u32)sim * 100 / 85;
            int hmin = 1, hmax = 1;
            if (md->hit_max > 1) {
                hmin = md->hit_min ? md->hit_min : 2;
                hmax = md->hit_max;
                if (atk->ability == ABILITY_SKILL_LINK) hmin = hmax;
            }
            lo *= hmin;
            hi *= hmax;
            if ((def->ability == ABILITY_STURDY || def->item == ITEM_FOCUS_SASH) && def->hp == def->maxhp && hmax == 1) {
                if (lo >= def->hp) lo = def->hp - 1;
                if (hi >= def->hp) hi = def->hp - 1;
            }
            *out_min = lo > 0xFFFF ? 0xFFFF : lo;
            *out_max = hi > 0xFFFF ? 0xFFFF : hi;
            return;
        }
        if (sim == 0)
            return;
    }
    type = ai_move_type(v, atk, move);
    power = variable_power(v, atk, def, move, md->power);
    if (atk->ability == ABILITY_FLASH_FIRE && (atk->vflags & V_FLASH_FIRE) && type == TYPE_FIRE)
        power = power * 3 / 2;
    power = mod12(power, basepower_mod(v, atk, def, move, type, power, md));
    if (power < 1) power = 1;

    physical = md->category == CAT_PHYSICAL;
    /* attack */
    a = atk->stat[physical ? STAT_ATK : STAT_SPA];
    {
        int st = atk->stage[physical ? STAGE_ATK : STAGE_SPA];
        if (crit && st < 0) st = 0;
        if (def->ability == ABILITY_UNAWARE) st = 0;
        a = stage_apply(a, st);
    }
    mod = 4096;
    if (physical) {
        if (atk->ability == ABILITY_HUGE_POWER || atk->ability == ABILITY_PURE_POWER) mod = chain12(mod, 8192);
        if (atk->ability == ABILITY_HUSTLE) mod = chain12(mod, 6144);
        if (atk->ability == ABILITY_GUTS && atk->status != ST_NONE) mod = chain12(mod, 6144);
        if (atk->item == ITEM_CHOICE_BAND) mod = chain12(mod, 6144);
    } else {
        if (atk->ability == ABILITY_SOLAR_POWER && weather_active(v) == WEATHER_SUN) mod = chain12(mod, 6144);
        if (atk->item == ITEM_CHOICE_SPECS) mod = chain12(mod, 6144);
    }
    if (atk->hp * 3 <= atk->maxhp &&
        ((atk->ability == ABILITY_OVERGROW && type == TYPE_GRASS) ||
         (atk->ability == ABILITY_BLAZE && type == TYPE_FIRE) ||
         (atk->ability == ABILITY_TORRENT && type == TYPE_WATER) ||
         (atk->ability == ABILITY_SWARM && type == TYPE_BUG)))
        mod = chain12(mod, 6144);
    if (atk->ability == ABILITY_DEFEATIST && atk->hp * 2 <= atk->maxhp) mod = chain12(mod, 2048);
    if (def->ability == ABILITY_THICK_FAT && (type == TYPE_FIRE || type == TYPE_ICE)) mod = chain12(mod, 2048);
    a = mod12(a, mod);
    if (a < 1) a = 1;

    /* defense */
    d = def->stat[physical ? STAT_DEF : STAT_SPD];
    {
        int st = def->stage[physical ? STAGE_DEF : STAGE_SPD];
        if (crit && st > 0) st = 0;
        if (atk->ability == ABILITY_UNAWARE) st = 0;
        d = stage_apply(d, st);
    }
    mod = 4096;
    if (def->item == ITEM_EVIOLITE) mod = chain12(mod, 6144);
    if (physical && def->ability == ABILITY_MARVEL_SCALE && def->status != ST_NONE) mod = chain12(mod, 6144);
    if (!physical && weather_active(v) == WEATHER_SAND && has_type(def, TYPE_ROCK)) mod = chain12(mod, 6144);
    d = mod12(d, mod);
    if (d < 1) d = 1;

    base = (u32)((2 * atk->level / 5 + 2) * power * a / d) / 50 + 2;

    w = weather_active(v);
    if ((w == WEATHER_SUN && type == TYPE_FIRE) || (w == WEATHER_RAIN && type == TYPE_WATER))
        base = mod12(base, 6144);
    else if ((w == WEATHER_SUN && type == TYPE_WATER) || (w == WEATHER_RAIN && type == TYPE_FIRE))
        base = mod12(base, 2048);
    if (crit)
        base = base * 2;

    {
        u32 lo = base * 85 / 100, hi = base;
        u32 r[2];
        int k;
        r[0] = lo; r[1] = hi;
        for (k = 0; k < 2; k++) {
            u32 x = r[k];
            if (has_type(atk, type))
                x = mod12(x, atk->ability == ABILITY_ADAPTABILITY ? 8192 : 6144);
            eff = ai_type_mult16(type, def);
            if (atk->ability == ABILITY_SCRAPPY && eff == 0) eff = 16;
            x = x * eff / 16;
            if (atk->ability == ABILITY_TINTED_LENS && eff < 16) x *= 2;
            if (physical && atk->status == ST_BURN && atk->ability != ABILITY_GUTS)
                x = mod12(x, 2048);
            mod = 4096;
            if (!crit && def_side) {
                if ((physical && def_side->reflect) || (!physical && def_side->light_screen))
                    mod = chain12(mod, 2048);
            }
            if (def->ability == ABILITY_MULTISCALE && def->hp == def->maxhp) mod = chain12(mod, 2048);
            if ((def->ability == ABILITY_FILTER || def->ability == ABILITY_SOLID_ROCK) && eff > 16)
                mod = chain12(mod, 3072);
            if (atk->item == ITEM_EXPERT_BELT && eff > 16) mod = chain12(mod, 4915);
            if (atk->item == ITEM_LIFE_ORB) mod = chain12(mod, 5324);
            x = mod12(x, mod);
            if (x < 1 && eff) x = 1;
            r[k] = x;
        }
        /* multi-hit */
        hits_min = hits_max = 1;
        if (md->hit_max > 1) {
            hits_min = md->hit_min ? md->hit_min : 2;
            hits_max = md->hit_max;
            if (atk->ability == ABILITY_SKILL_LINK) hits_min = hits_max;
        }
        r[0] *= hits_min;
        r[1] *= hits_max;
        if (def->ability == ABILITY_STURDY && def->hp == def->maxhp && hits_max == 1) {
            if (r[0] >= def->hp) r[0] = def->hp - 1;
            if (r[1] >= def->hp) r[1] = def->hp - 1;
        }
        if (def->item == ITEM_FOCUS_SASH && def->hp == def->maxhp && hits_max == 1) {
            if (r[0] >= def->hp) r[0] = def->hp - 1;
            if (r[1] >= def->hp) r[1] = def->hp - 1;
        }
        *out_min = r[0] > 0xFFFF ? 0xFFFF : r[0];
        *out_max = r[1] > 0xFFFF ? 0xFFFF : r[1];
    }
}

/* hit chance in % (accuracy x stages, weather, abilities and items) */
int ai_acc_pct(const AiView *v, const AiMon *atk, const AiMon *def, u16 move)
{
    const AiMoveData *md = ai_move(move);
    int acc = md->accuracy;
    int st;
    if (acc > 100 || atk->ability == ABILITY_NO_GUARD || def->ability == ABILITY_NO_GUARD)
        return 100;
    if ((move == MOVE_THUNDER || move == MOVE_HURRICANE) && v->weather == WEATHER_RAIN)
        return 100;
    if (move == MOVE_BLIZZARD && v->weather == WEATHER_HAIL)
        return 100;
    if ((move == MOVE_THUNDER || move == MOVE_HURRICANE) && v->weather == WEATHER_SUN)
        acc = 50;
    if (atk->ability == ABILITY_COMPOUNDEYES) acc = acc * 13 / 10;
    if (atk->ability == ABILITY_HUSTLE && md->category == CAT_PHYSICAL) acc = acc * 8 / 10;
    st = atk->stage[STAGE_ACC] - def->stage[STAGE_EVA];
    if (atk->ability == ABILITY_KEEN_EYE && def->stage[STAGE_EVA] > 0) st = atk->stage[STAGE_ACC];
    if (st > 6) st = 6;
    if (st < -6) st = -6;
    acc = st >= 0 ? acc * (3 + st) / 3 : acc * 3 / (3 - st);
    if (def->item == ITEM_BRIGHTPOWDER || def->item == ITEM_LAX_INCENSE) acc = acc * 9 / 10;
    if (v->weather == WEATHER_SAND && def->ability == ABILITY_SAND_VEIL) acc = acc * 8 / 10;
    if (v->weather == WEATHER_HAIL && def->ability == ABILITY_SNOW_CLOAK) acc = acc * 8 / 10;
    if (v->gravity) acc = acc * 5 / 3;
    return acc > 100 ? 100 : acc;
}
