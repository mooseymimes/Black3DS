/* Battle Lab team rolls are independent of the adventure's random stream. */
#include "teams.h"
#include <string.h>

typedef struct {
    uint32_t offset;
    uint8_t width, height, palette, flags, type[2];
    char name[11];
} LabSpecies;

typedef struct {
    uint16_t move_set, items[4];
} LabBand;

typedef struct {
    uint32_t weak, resist, immune;
    uint8_t attack, special, speed, bulk, weather;
} LabProfile;

typedef struct {
    uint8_t type, category, power, target, weather, support;
    char name[13];
} LabMove;

#include "ctr_lab_data.h"

const char *lab_name(unsigned sp)
{
    return sp <= LAB_SPECIES ? lab_catalog[sp].name : "";
}

unsigned lab_type(unsigned sp, unsigned slot)
{
    return sp <= LAB_SPECIES && slot < 2 ? lab_catalog[sp].type[slot] : 0;
}

const char *lab_type_name(unsigned type)
{
    static const char *const names[LAB_TYPES] = {
        "NORMAL", "FIGHTING", "FLYING", "POISON", "GROUND", "ROCK", "BUG",
        "GHOST", "STEEL", "FIRE", "WATER", "GRASS", "ELECTRIC", "PSYCHIC",
        "ICE", "DRAGON", "DARK"
    };
    return type < LAB_TYPES ? names[type] : "";
}

const char *lab_move_name(unsigned id)
{
    return id < sizeof lab_moves / sizeof *lab_moves ? lab_moves[id].name : "";
}

unsigned lab_move_type(unsigned id)
{
    return id < sizeof lab_moves / sizeof *lab_moves ? lab_moves[id].type : 0;
}

uint32_t lab_pixel(unsigned sp, unsigned x, unsigned y)
{
    if (!sp || sp > LAB_SPECIES) return 0;
    const LabSpecies *mon = &lab_catalog[sp];
    x -= (32u - mon->width) / 2;
    y -= (32u - mon->height) / 2;
    if (x >= mon->width || y >= mon->height) return 0;
    unsigned pos = mon->offset + y * ((mon->width + 1u) / 2) + x / 2;
    unsigned color = (lab_icons[pos] >> (4 * (x & 1))) & 15;
    return lab_palette[mon->palette * 16 + color];
}

unsigned lab_random(uint32_t *seed, unsigned limit)
{
    uint32_t x = *seed ? *seed : 0xBA77u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *seed = x;
    return (unsigned)(((uint64_t)x * limit) >> 32);
}

static unsigned eligible(unsigned sp, unsigned pool, const uint16_t taken[6])
{
    enum { FINAL = 2, LEGEND = 4 };
    unsigned flags = lab_catalog[sp].flags;
    if (pool && !(flags & FINAL)) return 0;
    if (pool == 2 && (flags & LEGEND)) return 0;
    if (taken)
        for (int i = 0; i < 6; ++i)
            if (sp == taken[i]) return 0;
    return 1;
}

unsigned lab_roll(unsigned pool, const uint16_t taken[6], uint32_t *seed)
{
    if (pool > 2) return 0;
    /* Draw uniformly from the exact remaining pool, with no retry limit. */
    unsigned count = 0;
    for (unsigned sp = 1; sp <= LAB_SPECIES; ++sp)
        count += eligible(sp, pool, taken);
    unsigned choice = lab_random(seed, count);
    for (unsigned sp = 1; sp <= LAB_SPECIES; ++sp)
        if (eligible(sp, pool, taken) && choice-- == 0) return sp;
    return 0;
}

static void build_mon(LabMon *mon, uint16_t sp, const LabSide *side, uint32_t *seed)
{
    unsigned level = side->level;
    if (!side->mode) {
        unsigned spread = level / 10;
        level = level - spread + lab_random(seed, 2 * spread + 1);
        if (level > 100) level = 100;
    }
    mon->species = sp;
    mon->level = (uint8_t)level;
    const LabBand *band = &lab_bands[(sp - 1u) * 20 + level / 5 - 1];
    const uint16_t *moves = lab_move_sets[band->move_set];
    if (side->varied) {
        /* Keep Hard's first move and draw up to three more without replacement. */
        uint16_t pool[8];
        memcpy(pool, moves, sizeof pool);
        unsigned count = 1;
        while (count < 8 && pool[count]) ++count;
        mon->moves[0] = pool[0];
        for (unsigned i = 1; i < 4 && i < count; ++i) {
            unsigned pick = i + lab_random(seed, count - i);
            mon->moves[i] = pool[pick];
            pool[pick] = pool[i];
        }
    } else {
        memcpy(mon->moves, moves, sizeof mon->moves);
    }
    if (side->items) mon->item = band->items[lab_random(seed, 4)];
}

int lab_resolve(LabMon out[6], const LabSide *side, unsigned pool,
                int doubles, uint32_t *seed)
{
    memset(out, 0, sizeof *out * 6);
    if (pool > 2 || side->mode > 1 || side->size < 1 || side->size > 6 ||
        side->level < 5 || side->level > 100 || side->level % 5 ||
        side->items > 1 || side->varied > 1) return 0;
    unsigned size = doubles && side->size == 1 ? 2 : side->size;
    uint16_t species[6] = {0};
    /* Reserve every manual choice before rolling any empty slots. */
    if (side->mode)
        for (unsigned i = 0; i < side->size; ++i) {
            if (side->picks[i] > LAB_SPECIES) return 0;
            species[i] = side->picks[i];
        }
    for (unsigned i = 0; i < size; ++i) {
        if (!species[i]) species[i] = (uint16_t)lab_roll(pool, species, seed);
        if (!species[i]) return 0;
        build_mon(&out[i], species[i], side, seed);
    }
    return (int)size;
}

/* Evaluate the actual four moves and the combined defensive type chart
 * of a team. Avoid ranking a species for coverage it didn't roll. */
static int team_score(const LabMon *team, int n, int doubles, unsigned weather, unsigned room)
{
    enum { ROCK=5, STEEL=8, FIRE=9, WATER=10, GROUND=4, ICE=14 };
    enum { RAIN=1, SUN=2, SAND=3, HAIL=4, TRICK_ROOM=1 };
    unsigned climate = weather ? 1u << (weather - 1) : 0;
    uint32_t types=0, weak=0, resist=0, coverage=0;
    int score=0, physical=0, special=0, bulky=0, support=0, fast=0;
    for (int i=0; i<n; ++i) {
        const LabMon *m=&team[i];
        const LabProfile *p=&lab_profiles[m->species];
        const uint8_t *t=lab_catalog[m->species].type;
        uint32_t own=(1u << t[0]) | (1u << t[1]);
        score -= 7 * __builtin_popcount(types & own);
        score -= 5 * __builtin_popcount(weak & p->weak);
        types |= own;
        weak |= p->weak;
        resist |= p->resist;

        int power[3]={0}, utility=0, partner=0, benefits=0;
        uint32_t attacks=0;
        for (int j=0; j<4 && m->moves[j]; ++j) {
            const LabMove *move=&lab_moves[m->moves[j]];
            if (move->support==1) utility=1;
            if (move->support==2) partner=1;
            if (!move->category || move->category>2 || !move->power) continue;
            uint32_t bit=1u << move->type;
            attacks |= bit;
            coverage |= lab_coverage[move->type];
            if (move->power>power[move->category]) power[move->category]=move->power;
            benefits |= move->weather;
            if (doubles && i<2) {
                if (move->target==5) score+=4; /* Both foes. */
                if (move->target==4) {
                    /* Earthquake beside Flying or Levitate is safe. */
                    const LabProfile *ally=&lab_profiles[team[i^1].species];
                    score += (ally->immune & bit) ? 12 : (ally->weak & bit) ? -15 : -6;
                }
            }
        }
        if (!attacks) score-=45;
        else {
            if (attacks & own) score+=5;
            if (power[1]*p->attack >= power[2]*p->special) physical=1;
            else special=1;
        }
        bulky |= p->bulk>=85;
        fast |= p->speed>=90;
        support |= utility || (doubles && partner);
        if (partner) score += doubles ? (i<2 ? 8 : 3) : -8;

        /* Reward immediate users of the selected field, especially leads.
         * A species with a possible weather ability gets a smaller bonus. */
        int field=(p->weather & climate) ? 6 : 0;
        if (benefits & climate) field+=12;
        if (weather==RAIN || weather==SUN) {
            if (attacks & (1u << (weather==RAIN ? WATER : FIRE))) field+=16;
            if (attacks & (1u << (weather==RAIN ? FIRE : WATER))) field-=9;
        } else if (weather==SAND) {
            if (own & ((1u << GROUND) | (1u << STEEL) | (1u << ROCK))) field+=12;
            if (own & (1u << ROCK)) field+=5;
        } else if (weather==HAIL && (own & (1u << ICE))) field+=16;
        if (room==TRICK_ROOM) field+=(80-(int)p->speed)/3;
        score += field + (i<=!!doubles ? field/2 : 0);
    }
    score += 3 * __builtin_popcount(coverage);
    score -= 4 * __builtin_popcount(weak & ~resist);
    if (physical && special) score+=14;
    if (bulky) score+=7;
    if (support) score+=6;
    if (fast && room!=TRICK_ROOM) score+=6;
    return score;
}

/* The guest replays the host's roll, including on older versions. Choose
 * between seeds instead of editing a recipe after the peer would build it.
 * Use a bounded number of candidates and ordinary integer arithmetic. */
uint32_t lab_team_seed(const LabSide sides[2], unsigned pool, int doubles,
                       unsigned weather, unsigned room, uint32_t seed)
{
    if (weather>4 || room>3) return seed;
    int random[2]={0};
    for (int s=0; s<2; ++s) {
        const LabSide *side=&sides[s];
        if (side->mode==2) continue; /* My Party always uses the save. */
        if (side->size>6) return seed;
        random[s]=!side->mode || (doubles && side->size==1);
        for (unsigned i=0; i<side->size; ++i)
            if (!side->picks[i]) random[s]=1;
    }
    if (!random[0] && !random[1]) return seed;
    uint32_t best=seed;
    int high=0;
    for (unsigned trial=0; trial<32; ++trial) {
        uint32_t cursor=seed;
        int value[2]={0};
        for (int s=0; s<2; ++s) {
            if (sides[s].mode==2) continue;
            LabMon team[6];
            int n=lab_resolve(team,&sides[s],pool,doubles,&cursor);
            if (!n) return seed;
            if (random[s]) value[s]=team_score(team,n,doubles,weather,room)*6/n;
        }
        /* Give extra weight to the weaker roll when both teams are random.
         * Neither team's score uses the opposing roster or its weaknesses. */
        int score=value[0]+value[1];
        if (random[0] && random[1]) score+=value[0]<value[1] ? value[0] : value[1];
        if (!trial || score>high) { high=score; best=seed; }
        seed+=0x9e3779b9u;
    }
    return best;
}
