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
