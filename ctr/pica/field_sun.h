#pragma once

/* Snapshot valid from FIELD_LIGHT_Reflect up to the next GX swap.
 * No pointer into game memory survives a map change. */
typedef struct CtrFieldSun {
    unsigned seconds, season, outdoor;
    unsigned night;       /* 0 at daylight, 256 at night */
    unsigned color, fog;  /* live RGB555, after the game's own blending */
    int dx, dy, dz;       /* slot zero, fx16 direction */
    int east;             /* apparent solar position, -4096 to +4096 */
    float distance;       /* camera to its target, in unprojected fx32 units */
} CtrFieldSun;
const CtrFieldSun *ctr_field_sun(void);
void ctr_field_location(int outside);
void ctr_field_clock(unsigned seconds, unsigned season, unsigned dawn, unsigned dusk);
void ctr_field_seconds(unsigned seconds);
void ctr_field_lights(unsigned color, unsigned fog, int x, int y, int z);
void ctr_field_camera(int x, int y, int z);
void ctr_field_end(void);

/* Opaque world batches only. The presentation layer sees their ordinary
 * texture alpha after a second texture combiner has mixed the haze. */
enum { CTR_HAZE_BATCH = 0x100 };
void pica_haze_color(unsigned color);
