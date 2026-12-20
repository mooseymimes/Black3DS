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

static int mold_breaker(const AiMon *m)
{
    return m->ability == ABILITY_MOLD_BREAKER || m->ability == ABILITY_TURBOBLAZE ||
           m->ability == ABILITY_TERAVOLT;
}

static u16 active_item(const AiView *v, const AiMon *m)
{
    return (v->magic_room || (m->vflags & V_EMBARGO) || m->ability == ABILITY_KLUTZ) ? 0 : m->item;
}

/* Plates and gems use the same order. The extra Normal entry is gem only. */
static const u8 item_types[] = {
    TYPE_FIRE, TYPE_WATER, TYPE_ELECTRIC, TYPE_GRASS, TYPE_ICE, TYPE_FIGHTING,
    TYPE_POISON, TYPE_GROUND, TYPE_FLYING, TYPE_PSYCHIC, TYPE_BUG, TYPE_ROCK,
    TYPE_GHOST, TYPE_DRAGON, TYPE_DARK, TYPE_STEEL, TYPE_NORMAL
};

/* Resolve immunities per type so Earthquake vs a grounded Flying/Steel target
 * still hits Steel super effectively. Mold Breaker bypasses only abilities. */
static int move_mult16(const AiView *v, const AiMon *atk, const AiMon *def, u8 type)
{
    int scrappy = atk->ability == ABILITY_SCRAPPY && (type == TYPE_NORMAL || type == TYPE_FIGHTING);
    int grounded = type == TYPE_GROUND && (v->gravity || active_item(v, def) == ITEM_IRON_BALL);
    int mult = 16;
    for (int i = 0; i < 2; ++i) {
        u8 t = def->types[i];
        if ((i && t == def->types[0]) || (grounded && t == TYPE_FLYING) || (scrappy && t == TYPE_GHOST))
            continue;
        mult = mult * s_chart[type][t] / 2;
    }
    return mult;
}

u8 ai_move_type(const AiView *v, const AiMon *atk, u16 move)
{
    const AiMoveData *md = ai_move(move);
    if (atk->ability == ABILITY_NORMALIZE)
        return TYPE_NORMAL;
    if (move == MOVE_HIDDEN_POWER && atk->hidden_type && atk->hidden_type <= TYPE_DARK)
        return atk->hidden_type;
    if (move == MOVE_WEATHER_BALL) {
        switch (weather_active(v)) {
        case WEATHER_SUN: return TYPE_FIRE;
        case WEATHER_RAIN: return TYPE_WATER;
        case WEATHER_HAIL: return TYPE_ICE;
        case WEATHER_SAND: return TYPE_ROCK;
        }
    }
    if (move == MOVE_JUDGMENT || move == MOVE_TECHNO_BLAST) {
        u16 item = active_item(v, atk);
        if (move == MOVE_JUDGMENT && item >= ITEM_FLAME_PLATE && item <= ITEM_IRON_PLATE)
            return item_types[item - ITEM_FLAME_PLATE];
        if (move == MOVE_TECHNO_BLAST && item >= ITEM_DOUSE_DRIVE && item <= ITEM_CHILL_DRIVE) {
            static const u8 drives[] = { TYPE_WATER, TYPE_ELECTRIC, TYPE_FIRE, TYPE_ICE };
            return drives[item - ITEM_DOUSE_DRIVE];
        }
    }
    return md->type;
}

/* The Pledge moves are excluded by the engine's gem-use handler. */
int ai_uses_gem(const AiView *v, const AiMon *atk, u16 move)
{
    u16 item = active_item(v, atk);
    return item >= ITEM_FIRE_GEM && item <= ITEM_NORMAL_GEM &&
           move != MOVE_FIRE_PLEDGE && move != MOVE_WATER_PLEDGE && move != MOVE_GRASS_PLEDGE &&
           ai_move(move)->category != CAT_STATUS && ai_move_type(v, atk, move) == item_types[item - ITEM_FIRE_GEM];
}

/* abilities that make a move do nothing (attacker without Mold Breaker) */
int ai_is_immune(const AiView *v, const AiMon *atk, const AiMon *def, u16 move)
{
    const AiMoveData *md = ai_move(move);
    u8 t = ai_move_type(v, atk, move);
    int mold = mold_breaker(atk);
    if (md->category != CAT_STATUS || md->power) {
        if (!move_mult16(v, atk, def, t)) return 1;
        if (t == TYPE_GROUND && !v->gravity && active_item(v, def) != ITEM_IRON_BALL &&
            (active_item(v, def) == ITEM_AIR_BALLOON || (!mold && def->ability == ABILITY_LEVITATE)))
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
        return md->category != CAT_STATUS && move_mult16(v, atk, def, t) <= 16;
    }
    return 0;
}

int ai_effective_speed(const AiView *v, const AiMon *m, const AiSide *side)
{
    int s = stage_apply(m->stat[STAT_SPE], m->stage[STAGE_SPE]);
    int w = weather_active(v);
    u16 item = active_item(v, m);
    u32 mod = 4096;
    if (item == ITEM_CHOICE_SCARF) mod = chain12(mod, 6144);
    if (item == ITEM_IRON_BALL || item == ITEM_MACHO_BRACE || item == ITEM_POWER_ANKLET ||
        item == ITEM_POWER_BAND || item == ITEM_POWER_BELT || item == ITEM_POWER_BRACER ||
        item == ITEM_POWER_LENS || item == ITEM_POWER_WEIGHT)
        mod /= 2;
    if ((m->ability == ABILITY_SWIFT_SWIM && w == WEATHER_RAIN) ||
        (m->ability == ABILITY_CHLOROPHYLL && w == WEATHER_SUN) ||
        (m->ability == ABILITY_SAND_RUSH && w == WEATHER_SAND))
        mod *= 2;
    if (m->ability == ABILITY_QUICK_FEET && m->status != ST_NONE)
        mod = chain12(mod, 6144);
    if (m->ability == ABILITY_UNBURDEN && !m->item && (m->vflags & V_UNBURDEN))
        mod *= 2;
    if (side && side->tailwind)
        mod *= 2;
    if (m->ability == ABILITY_SLOW_START && m->turns_out < 5)
        mod /= 2;
    s = mod12(s, mod);
    if (m->status == ST_PARALYSIS && m->ability != ABILITY_QUICK_FEET) s /= 4;
    return s > 10000 ? 10000 : s;
}

static int weight_hg(const AiView *v, const AiMon *m, int ignore_ability)
{
    int weight = m->weight;
    if (!ignore_ability && m->ability == ABILITY_HEAVY_METAL) weight *= 2;
    if (!ignore_ability && m->ability == ABILITY_LIGHT_METAL) weight /= 2;
    if (active_item(v, m) == ITEM_FLOAT_STONE) weight /= 2;
    return weight ? weight : 1;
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
    case MOVE_LOW_KICK: case MOVE_GRASS_KNOT: {
        if (!def->weight) return 60;
        int w = weight_hg(v, def, mold_breaker(atk));
        return w < 100 ? 20 : w < 250 ? 40 : w < 500 ? 60 : w < 1000 ? 80 : w < 2000 ? 100 : 120;
    }
    case MOVE_HEAT_CRASH: case MOVE_HEAVY_SLAM: {
        if (!atk->weight || !def->weight) return 60;
        int ratio = weight_hg(v, atk, 0) / weight_hg(v, def, mold_breaker(atk));
        return ratio >= 5 ? 120 : ratio < 2 ? 40 : 20 * (ratio + 1);
    }
    case MOVE_RETURN: case MOVE_FRUSTRATION: {
        int friendship = atk->friendship ? atk->friendship - 1 : 255;
        int p = (move == MOVE_RETURN ? friendship : 255 - friendship) * 2 / 5;
        return p ? p : 1;
    }
    case MOVE_MAGNITUDE: return 71;
    case MOVE_PRESENT: return 40;
    case MOVE_HIDDEN_POWER: return atk->hidden_power ? atk->hidden_power : 60;
    case MOVE_TRUMP_CARD:
        for (int i = 0; i < 4; ++i) {
            if (atk->moves[i] != move || !atk->pp[i]) continue;
            int pp = atk->pp[i] - 1;
            return !pp ? 200 : pp == 1 ? 80 : pp == 2 ? 60 : pp == 3 ? 50 : 40;
        }
        return 40;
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
    case MOVE_ACROBATICS: return !atk->item || ai_uses_gem(v, atk, move) ? power * 2 : power;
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
    u16 item = active_item(v, atk);
    if (item >= ITEM_FLAME_PLATE && item <= ITEM_IRON_PLATE && item_types[item - ITEM_FLAME_PLATE] == type)
        m = chain12(m, 4915);
    if (ai_uses_gem(v, atk, move)) m = chain12(m, 6144);
    if (def->ability == ABILITY_DRY_SKIN && type == TYPE_FIRE && !mold_breaker(atk))
        m = chain12(m, 5120);
    if (atk->ability == ABILITY_TECHNICIAN && power <= 60) m = chain12(m, 6144);
    if (atk->ability == ABILITY_RECKLESS && md->recoil < 0) m = chain12(m, 4915);
    if (atk->ability == ABILITY_SHEER_FORCE && md->inflict_chance) m = chain12(m, 5325);
    if (atk->ability == ABILITY_SAND_FORCE && weather_active(v) == WEATHER_SAND &&
        (type == TYPE_ROCK || type == TYPE_GROUND || type == TYPE_STEEL))
        m = chain12(m, 5325);
    switch (item) {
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
    return m;
}

void ai_damage_range(const AiView *v, const AiMon *atk, const AiMon *def, const AiSide *def_side,
                     u16 move, int crit, u16 *out_min, u16 *out_max)
{
    const AiMoveData *md = ai_move(move);
    u8 type;
    const AiMon *source = move == MOVE_FOUL_PLAY ? def : atk;
    u16 offense_item = active_item(v, atk), defense_item = active_item(v, def);
    u16 defense_ability = mold_breaker(atk) ? 0 : def->ability;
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
        if (def->level > atk->level || defense_ability == ABILITY_STURDY) return;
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
            if ((defense_ability == ABILITY_STURDY || defense_item == ITEM_FOCUS_SASH) && def->hp == def->maxhp && hmax == 1) {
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
    power = mod12(power, basepower_mod(v, atk, def, move, type, power, md));
    if (power < 1) power = 1;

    physical = md->category == CAT_PHYSICAL;
    /* attack */
    a = source->stat[physical ? STAT_ATK : STAT_SPA];
    {
        int st = source->stage[physical ? STAGE_ATK : STAGE_SPA];
        if (crit && st < 0) st = 0;
        if (defense_ability == ABILITY_UNAWARE) st = 0;
        a = stage_apply(a, st);
    }
    mod = 4096;
    if (physical) {
        if (atk->ability == ABILITY_HUGE_POWER || atk->ability == ABILITY_PURE_POWER) mod = chain12(mod, 8192);
        if (atk->ability == ABILITY_HUSTLE) mod = chain12(mod, 6144);
        if (atk->ability == ABILITY_GUTS && atk->status != ST_NONE) mod = chain12(mod, 6144);
        if (atk->ability == ABILITY_SLOW_START && atk->turns_out < 5) mod = chain12(mod, 2048);
        if (offense_item == ITEM_CHOICE_BAND) mod = chain12(mod, 6144);
    } else {
        if (atk->ability == ABILITY_SOLAR_POWER && weather_active(v) == WEATHER_SUN) mod = chain12(mod, 6144);
        if (offense_item == ITEM_CHOICE_SPECS) mod = chain12(mod, 6144);
    }
    if (atk->hp * 3 <= atk->maxhp &&
        ((atk->ability == ABILITY_OVERGROW && type == TYPE_GRASS) ||
         (atk->ability == ABILITY_BLAZE && type == TYPE_FIRE) ||
         (atk->ability == ABILITY_TORRENT && type == TYPE_WATER) ||
         (atk->ability == ABILITY_SWARM && type == TYPE_BUG)))
        mod = chain12(mod, 6144);
    if (atk->ability == ABILITY_DEFEATIST && atk->hp * 2 <= atk->maxhp) mod = chain12(mod, 2048);
    if (atk->ability == ABILITY_FLASH_FIRE && (atk->vflags & V_FLASH_FIRE) && type == TYPE_FIRE)
        mod = chain12(mod, 6144);
    if (defense_ability == ABILITY_THICK_FAT && (type == TYPE_FIRE || type == TYPE_ICE)) mod = chain12(mod, 2048);
    a = mod12(a, mod);
    if (a < 1) a = 1;

    /* defense */
    int use_def = physical || move == MOVE_PSYSHOCK || move == MOVE_PSYSTRIKE || move == MOVE_SECRET_SWORD;
    d = def->stat[use_def ? STAT_DEF : STAT_SPD];
    {
        int st = def->stage[use_def ? STAGE_DEF : STAGE_SPD];
        if (crit && st > 0) st = 0;
        if (atk->ability == ABILITY_UNAWARE || move == MOVE_CHIP_AWAY || move == MOVE_SACRED_SWORD) st = 0;
        d = stage_apply(d, st);
    }
    mod = 4096;
    if (defense_item == ITEM_EVIOLITE) mod = chain12(mod, 6144);
    if (use_def && defense_ability == ABILITY_MARVEL_SCALE && def->status != ST_NONE) mod = chain12(mod, 6144);
    if (!use_def && weather_active(v) == WEATHER_SAND && has_type(def, TYPE_ROCK)) mod = chain12(mod, 6144);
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
            eff = move_mult16(v, atk, def, type);
            x = x * eff / 16;
            if (atk->ability == ABILITY_TINTED_LENS && eff < 16) x *= 2;
            if (physical && atk->status == ST_BURN && atk->ability != ABILITY_GUTS)
                x = mod12(x, 2048);
            mod = 4096;
            if (!crit && def_side) {
                if ((physical && def_side->reflect) || (!physical && def_side->light_screen))
                    mod = chain12(mod, (v->ally.present || v->foe2.present) ? 2732 : 2048);
            }
            if (defense_ability == ABILITY_MULTISCALE && def->hp == def->maxhp) mod = chain12(mod, 2048);
            if ((defense_ability == ABILITY_FILTER || defense_ability == ABILITY_SOLID_ROCK) && eff > 16)
                mod = chain12(mod, 3072);
            if (offense_item == ITEM_EXPERT_BELT && eff > 16) mod = chain12(mod, 4915);
            if (offense_item == ITEM_LIFE_ORB) mod = chain12(mod, 5324);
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
        if ((defense_ability == ABILITY_STURDY || defense_item == ITEM_FOCUS_SASH) &&
            def->hp == def->maxhp && hits_max == 1) {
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
    int w = weather_active(v);
    u16 item = active_item(v, def);
    int st;
    if (acc > 100 || atk->ability == ABILITY_NO_GUARD || def->ability == ABILITY_NO_GUARD)
        return 100;
    if ((move == MOVE_THUNDER || move == MOVE_HURRICANE) && w == WEATHER_RAIN)
        return 100;
    if (move == MOVE_BLIZZARD && w == WEATHER_HAIL)
        return 100;
    if ((move == MOVE_THUNDER || move == MOVE_HURRICANE) && w == WEATHER_SUN)
        acc = 50;
    if (atk->ability == ABILITY_COMPOUNDEYES) acc = acc * 13 / 10;
    if (atk->ability == ABILITY_HUSTLE && md->category == CAT_PHYSICAL) acc = acc * 8 / 10;
    st = atk->stage[STAGE_ACC] - def->stage[STAGE_EVA];
    if (move == MOVE_CHIP_AWAY || move == MOVE_SACRED_SWORD || atk->ability == ABILITY_UNAWARE)
        st = atk->stage[STAGE_ACC];
    if (st > 6) st = 6;
    if (st < -6) st = -6;
    acc = st >= 0 ? acc * (3 + st) / 3 : acc * 3 / (3 - st);
    if (item == ITEM_BRIGHTPOWDER || item == ITEM_LAX_INCENSE) acc = acc * 9 / 10;
    if (w == WEATHER_SAND && def->ability == ABILITY_SAND_VEIL && !mold_breaker(atk)) acc = acc * 8 / 10;
    if (w == WEATHER_HAIL && def->ability == ABILITY_SNOW_CLOAK && !mold_breaker(atk)) acc = acc * 8 / 10;
    if (v->gravity) acc = acc * 5 / 3;
    return acc > 100 ? 100 : acc;
}
