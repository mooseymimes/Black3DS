#ifndef CTR_LAB_TEAMS_H
#define CTR_LAB_TEAMS_H
#include <stdint.h>

enum { LAB_SPECIES = 649, LAB_TYPES = 17 };

typedef struct {
    uint16_t species;
    uint8_t level, pad;
    uint16_t item, moves[4];
} LabMon;

typedef struct {
    uint8_t mode, size, level, items, varied;
    uint16_t picks[6];
} LabSide;

/* Catalog IDs match Black. Slot 1 repeats the primary type for mono-types.
 * Icons are centered on 32x32, in the RGBA format of graphics_draw.inc. */
const char *lab_name(unsigned sp);
unsigned lab_type(unsigned sp, unsigned slot);
const char *lab_type_name(unsigned type);
const char *lab_move_name(unsigned id);
unsigned lab_move_type(unsigned id);
uint32_t lab_pixel(unsigned sp, unsigned x, unsigned y);

/* Pools: 0 all, 1 fully evolved, 2 fully evolved excluding legendaries.
 * An optional six-slot exclusion list lets one slot be rerolled in place. */
unsigned lab_random(uint32_t *seed, unsigned limit);
unsigned lab_roll(unsigned pool, const uint16_t taken[6], uint32_t *seed);

/* Modes: 0 random, 1 picked (0 = roll this slot). The battle layer handles
 * mode 2 (saved party). Levels 5..100 by 5, size 1..6. Returns 0 on error. */
int lab_resolve(LabMon out[6], const LabSide *side, unsigned pool,
                int doubles, uint32_t *seed);

/* Select a starting roll. Both peers still use lab_resolve to reproduce it. */
uint32_t lab_team_seed(const LabSide sides[2], unsigned pool, int doubles,
                       unsigned weather, unsigned room, uint32_t seed);
#endif
