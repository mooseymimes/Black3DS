/* cc -std=c11 -Wall -Wextra -Werror weather.c -o weather && ./weather */
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { CTR_BORDER = 32 };
static int eidos3ds_wide = 1, field = 1;
static int bw_overlay_is_loaded(unsigned id) { return field && id == 21; }
#include "../weather.inc"

int main(void)
{
    int surface = 0, rain = 0, snow = 0, other = 0;
    unsigned dc = 0x1010;
    ctr_weather_surface(&surface);
    assert(!ctr_weather_active() && !ctr_weather_margin(&surface));
    ctr_weather_tiles(&rain, 0, 128);
    assert(ctr_weather_active() && ctr_weather_margin(&surface) == 32*4096);
    assert(!ctr_weather_margin(&other) && !ctr_weather_margin(NULL));
    assert(ctr_weather_sprite(dc, 0) && ctr_weather_sprite(dc, 0xfc03));
    assert(!ctr_weather_sprite(dc, 4) && !ctr_weather_sprite(dc & ~16u, 0));

    /* Two independent registrations overlap in time. A task may reload
     * into a different allocation while the other one is still visible. */
    ctr_weather_tiles(&snow, 512, 256);
    for (unsigned mode=0; mode<4; ++mode) {
        unsigned ctl = dc | mode << 20;
        for (unsigned i=0; i<1024; ++i) {
            unsigned x = i * (32u << mode);
            assert(ctr_weather_sprite(ctl, 0xa800 | i) ==
                   (x < 128 || (x >= 512 && x < 768)));
        }
    }
    ctr_weather_tiles(&rain, 128, 64);
    assert(!ctr_weather_sprite(dc, 0) && ctr_weather_sprite(dc, 4));
    ctr_weather_tiles(&snow, 0, 0);
    ctr_weather_tiles(&snow, 0, 0);
    assert(!ctr_weather_sprite(dc, 16) && ctr_weather_sprite(dc, 5));
    eidos3ds_wide = 0;
    assert(!ctr_weather_active() && !ctr_weather_sprite(dc, 4));
    assert(!ctr_weather_margin(&surface));
    eidos3ds_wide = 1;
    field = 0;
    assert(!ctr_weather_sprite(dc, 4) && !ctr_weather_margin(&surface));
    field = 1;
    assert(ctr_weather_sprite(dc, 4));

    ctr_weather_tiles(&rain, ~0u, 32);
    assert(!ctr_weather_active());
    ctr_weather_tiles(&rain, 0x3ff00, 257);
    assert(!ctr_weather_active());
    ctr_weather_tiles(&rain, 0x3ff00, 256);
    assert(ctr_weather_sprite(dc | (3u << 20), 1023));
    ctr_weather_surface(NULL);
    assert(!ctr_weather_active());
    ctr_weather_surface(&other);
    assert(!ctr_weather_active() && !ctr_weather_margin(&surface));
    puts("Weather OBJ ranges, crossfade, reload, surface and field guards passed");
}
