/* Synthetic BG3 / GX crossover. Link with wide.c and the same G2D
 * sources as tests/run.sh. No game archive or save is needed. */
#include "wide_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

extern void ctr_bgfx_load(unsigned);
extern void ctr_bgfx_clear(void);
extern int ctr_bgfx_active(void);
extern int ctr_bgfx_sides(const G2dFrameDesc *, const u8 *, u8 *, u32);

static int battle = 1;
int bw_overlay_is_loaded(u32 id) { return battle && (id == 93 || id == 94); }
void bw_game_globals_register(void) {}

enum { X = CTR_WIDTH, H = G3D_SCREEN_H, B = CTR_BORDER, S = 2 * B };
static u8 raw[X * H * 4], reference[X * H * 4], out6[X * H * 3];
static u8 strips[S * H * 4], got[S * H * 4];

static void check(const G2dFrameDesc *d, u32 brightness)
{
    G2dFrameDesc ref = *d;
    G2dLayer3d world = *d->g3d;
    G2dBgLayer bg[4] = {0};
    bg[3] = d->bgs[3];
    bg[3].hofs -= B;
    ref.bgs = bg;
    world.width = X;
    world.rgba = raw;
    ref.g3d = &world;
    g2d_frame_compose_desc(&ref, X, H, reference);
    if (brightness) {
        for (unsigned i = 0; i < X * H; ++i) {
            u8 *rgb = out6 + 3*i;
            g2d_master_bright6(rgb, brightness & 31, brightness >> 14 == 1);
            for (int j = 0; j < 3; ++j) reference[4*i+j] = g2d_c6to8(rgb[j]);
        }
    }
    assert(ctr_bgfx_sides(d, strips, got, brightness));
    for (unsigned y = 0; y < H; ++y) {
        assert(!memcmp(got + 4*S*y, reference + 4*X*y, 4*B));
        assert(!memcmp(got + 4*(S*y+B), reference + 4*(X*y+X-B), 4*B));
    }
}

int main(void)
{
    static u16 entries[4096];
    static u8 tiles[64*8];
    static G2dColor colors[256];
    G2dPalette pal = {colors, 256};
    G2dNscr map = {.width=512,.height=512,.tiles_wide=64,.tiles_high=64,
                   .entries=entries,.count=4096};
    G2dNcgr chars = {.pixel_fmt=G2D_NCGR_FMT_8BPP, .tile_data=tiles,
                     .tile_data_size=sizeof tiles, .bytes_per_tile=64};
    for (unsigned i = 0; i < 4096; ++i) entries[i] = (i*3 + i/32 + i/1024) % 8;
    for (unsigned i = 0; i < sizeof tiles; ++i) tiles[i] = i%5 ? (i + i/31) % 255 + 1 : 0;
    for (unsigned i = 0; i < 256; ++i) colors[i] = (G2dColor){i, 255-i, i*3};
    for (unsigned i = 0; i < X*H; ++i) {
        raw[4*i] = i*7;
        raw[4*i+1] = i*11;
        raw[4*i+2] = i/3;
        raw[4*i+3] = (i%4)*85;
    }
    for (unsigned y = 0; y < H; ++y) {
        memcpy(strips + 4*S*y, raw + 4*X*y, 4*B);
        memcpy(strips + 4*(S*y+B), raw + 4*(X*y+X-B), 4*B);
    }
    G2dLayer3d layer = {.width=256,.height=H,.enabled=1,.priority=1,.rgba=raw};
    G2dBgLayer bg[4] = {0};
    bg[3] = (G2dBgLayer){.wrap=1,.enabled=1,.screen_size=G2D_BG_SIZE_512x512,
                         .nscr=&map,.ncgr=&chars,.pal=&pal};
    bg[1] = bg[3]; /* HUD. A different offset would contaminate the margins. */
    bg[1].hofs = 77;
    G2dBlend blend = {G2D_BLEND_ALPHA, G2D_LAYER_BG3, G2D_LAYER_BG0, 11, 7, 0};
    G2dWindows win = {0};
    G2dFrameDesc d = {.bgs=bg,.n_bgs=4,.g3d=&layer,.windows=&win,.blend=&blend,
                      .backdrop_pal=&pal,.out6=out6};
    assert(!ctr_bgfx_active());
    ctr_bgfx_load(0);
    for (unsigned i = 0; i < 6; ++i) {
        bg[3].hofs = (int[]){0, 3, 253, 256, 277, 511}[i];
        bg[3].vofs = (i * 103) & 511;
        bg[3].priority = i & 1;
        check(&d, (u32[]){0, 0x4004, 0x8009}[i%3]);
    }
    ctr_bgfx_load(126);
    bg[3].vofs = 64;
    check(&d, 0);
    bg[3].vofs++;
    assert(!ctr_bgfx_sides(&d, strips, got, 0));
    ctr_bgfx_load(3);
    win.win0.enabled = 1;
    assert(!ctr_bgfx_sides(&d, strips, got, 0));
    win.win0.enabled = 0;
    bg[3].enabled = 0;
    assert(!ctr_bgfx_sides(&d, strips, got, 0));
    bg[3].enabled = 1;
    battle = 0;
    assert(!ctr_bgfx_active());
    battle = 1;
    eidos3ds_wide = 0;
    assert(!ctr_bgfx_active());
    eidos3ds_wide = 1;
    ctr_bgfx_load(4);
    assert(!ctr_bgfx_active());
    ctr_bgfx_load(129);
    assert(!ctr_bgfx_active());
    ctr_bgfx_load(33);
    assert(ctr_bgfx_active());
    ctr_bgfx_clear();
    assert(!ctr_bgfx_sides(&d, strips, got, 0));
    puts("BG3 margins preserve scroll, layer order, transparency, blend and brightness");
    return 0;
}
