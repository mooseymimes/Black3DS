/* Native output from Eidos' GX command stream. The game submits one stream.
 * Rasterize a second view only for a perspective scene on the upper LCD.
 * The game's own framebuffer reads and display captures stay at DS size. */
#include "wide_internal.h"
#include "measure.h"
#include "overlay.h"

#include <string.h>

unsigned eidos3ds_depth;
unsigned ctr_stereo_style;
int eidos3ds_wide = 1;

enum { W = G3D_SCREEN_W, H = G3D_SCREEN_H, B = CTR_BORDER, SIDES = 2 * B };
enum { STYLE_AUTO, STYLE_POP_OUT, STYLE_SINK_IN, STYLE_OFF };

#include "weather.inc"
#include "weather_obj.inc"

/* One depth/edge/fog target shared by both passes. Keep only the additional
 * colour data until the 2D compositor consumes it, even on a held 3D frame. */
static u8 right_frame[H * W * 4];
static u8 margins[2][H * SIDES * 4];
static u8 display[2][H * CTR_WIDTH * 4];
static const u8 *left_frame, *pending;
static int active, visible;
static fx32 focus;
static s64 projection;
static fx32 pivot;
static int lo,hi;
static int gain;

void ctr_projection_params(float *plane, float *strength)
{
    *plane=projection*(1.f/4096);
    *strength=active==2 ? gain*(1.f/65536) : 0;
}

void ctr_projection_bounds(float *low, float *high, float *bend)
{
    *low=lo*(1.f/(100*(CTR_WIDTH/2)));
    *high=hi*(1.f/(100*(CTR_WIDTH/2)));
    *bend=pivot*(1.f/4096);
}

#ifdef __3DS__
static int direct_image;
/* A direct frame lives in a GPU texture until it is displayed. CPU pixels
 * are needed only for a requested diagnostic snapshot or LCD fallback. */
void ctr_mark_gpu_view(int views, u8 *top)
{
    extern void pica_view_buffers(u8 *, u8 *, u8 *);
    pending = NULL;
    visible = views;
    direct_image = views;
    pica_view_buffers(display[0],display[1],top);
}

#include "encounter.inc"
#endif

const unsigned char *eidos3ds_screen(int right)
{
    if (!visible || !eidos3ds_wide) return NULL;
    return display[right && visible == 2];
}

int ctr_direct_view(u32 dc, u32 power, u32 capture, u32 scroll)
{
    /* Direct graphics, BG0=3D, main engine on top, no forced blank.
     * Keep feedback, VRAM captures, scrolling wipes and screen swaps at
     * their authored resolution. */
    return eidos3ds_wide && (dc & 0x30188u) == 0x10108u &&
           (power & 0x8000u) && !(capture & 0x80000000u) && !(scroll & 511u);
}

void ctr_reset_view(void)
{
    pending = left_frame = NULL;
    active = visible = 0;
    focus = 0;
}

int ctr_begin_view(const G3dGeom *g, int direct)
{
    CtrViewStats stats=ctr_view_measure(g->verts,direct && g->n_polys ? g->n_verts : 0);
    return ctr_view_finish(&stats);
}

/* This entry point is only for a confirmed wide field with the slider
 * down. No partial depth measurement should seed stereo history. */
int ctr_view_mono_field(void)
{
    pending = left_frame = NULL;
    visible = 0;
    gain = focus = 0;
    projection = pivot = 0;
    lo = -300;
    hi = 300;
    active = 1;
    return active;
}

/* Near the wall of a room only one side has geometry past the edge. The
 * other margin is as empty as the space beyond that wall. Refusing such a
 * view costs a readback and software composition for the whole visit. */
int ctr_rooms = 1;
/* A move can hide the stage behind a full-screen picture, or point the
 * camera where nothing reaches the screen edges. The margins opened with
 * the battle, so keep them, and the direct path with them, until it ends.
 * Every move animation runs with the three text layers off. */
int ctr_effects = 1;
static int battle_open;
static int effect_view(void)
{
    extern u32 bw_io_read32(u32);
    return ctr_effects && battle_open &&
           (ctr_bgfx_active() || (bw_io_read32(0x04000000u) & ~0x1000u) == 0x00110118u);
}
unsigned ctr_room_views;

int ctr_view_accepts(const CtrViewStats *s)
{
    const int battle = bw_overlay_is_loaded(93) && bw_overlay_is_loaded(94);
    if (!battle) battle_open = 0;
    if (!s->n || s->farthest-s->closest < s->farthest/32) return battle && effect_view();
    if (s->left && s->right) {
        battle_open |= battle;
        return 1;
    }
    if (battle) return effect_view();
    return ctr_rooms && (s->left || s->right) && bw_overlay_is_loaded(21);
}

int ctr_view_finish(const CtrViewStats *s)
{
    active = visible = 0;
    pivot = 0;
    pending = left_frame = NULL;
    /* Juniper's introduction also uses a perspective matrix, to place
     * billboards on a flat DS background. Require both real depth and
     * actual geometry outside the edges before exposing the margins. */
    if (!ctr_view_accepts(s)) {
        focus = 0;
        return 0;
    }
    if (!s->left || !s->right) ++ctr_room_views;

    unsigned style = ctr_stereo_style <= STYLE_OFF ? ctr_stereo_style : STYLE_AUTO;
    unsigned strength = eidos3ds_depth > 100 ? 100 : eidos3ds_depth;
    if (style == STYLE_OFF) strength = 0;
    /* The idle camera sweeps the player through W ~11..14. Keep the
     * original projection through W=16, then double the slope in clip
     * space. Disparity grows continuously from 5-50/W to 10-130/W,
     * limited to 0..6 source pixels behind the HUD at full depth. */
    if (bw_overlay_is_loaded(93) && bw_overlay_is_loaded(94)) {
        focus = 0;  /* Reacquire the field camera on return. */
        projection = 10 * 4096;
        pivot = 16 * 4096;
        lo = -3 * (int)strength;
        hi = 0;
        gain = (int)(strength * 5u * 65536u / (200u * (CTR_WIDTH/2u)));
        active = strength ? 2 : 1;
        return active;
    }

    /* Keep tracking the same central subject when switching styles. Using
     * the closest/farthest vertex as focus flattens a deep map at the cap. */
    s64 target = s->center_n ? s->center_sum/s->center_n : s->sum/s->n;
    if (target > 2LL*focus || 2*target < focus) focus = (fx32)target;
    else focus += (fx32)((target - focus) / 16);

    /* Left-eye shift in source pixels at full strength is normally
     * 12*(focus/W-1). Map its -3..3 range to 0..3 or -3..0 by halving
     * and adding +/-1.5. Fold the bias into the projection so the PICA
     * vertex program takes exactly the same number of instructions. */
    unsigned twice_gain=24;
    projection=focus;
    lo=-300; hi=300;
    if (style==STYLE_POP_OUT) {
        twice_gain=9;
        projection=(s64)focus*4/3;
        lo=0; hi=3*(int)strength;
    } else if (style==STYLE_SINK_IN) {
        twice_gain=15;
        projection=(s64)focus*4/5;
        lo=-3*(int)strength; hi=0;
    }
    gain = (int)(strength * twice_gain * 65536u / (200u * (CTR_WIDTH/2u)));
    active = strength ? 2 : 1;
    return active;
}

static s32 eye_offset(const G3dVertex *v)
{
    if (v->ctr_perspective!=1 || !gain || v->w <= 0) return 0;
    s64 offset = projection - v->w;
    if (pivot && v->w > pivot) offset += pivot - v->w;
    s64 delta = offset * gain / 65536;
    s64 bound = (s64)v->w * (delta<0 ? lo : hi) / (100*(CTR_WIDTH/2));
    if (delta<0 ? delta<bound : delta>bound) delta = bound;
    return (s32)delta;
}

void ctr_project_pair(const G3dGeom *g, s32 (*x)[2])
{
    for (u32 i = 0; i < g->n_verts; ++i) {
        const G3dVertex *v = &g->verts[i];
        s32 middle = (s32)((s64)v->x * 4 / 5);
        s32 delta = active == 2 ? eye_offset(v) : 0;
        x[i][0] = middle + delta;
        x[i][1] = middle - delta;
    }
}

void ctr_project_eye(G3dGeom *g, int right)
{
    /* The sorted swap list is consumed immediately after these passes.
     * First pass widens X before clipping. Signed parallel-camera offset
     * in clip space gives pixels proportional to focus / w - 1 after
     * division. Cap disparity at 6 of 320 pixels. UI planes stay together.
     * Right runs first, so the left pass reverses that offset in place. */
    for (u32 i = 0; i < g->n_verts; ++i) {
        G3dVertex *v = &g->verts[i];
        s64 x = v->x;
        if (right || active == 1) x = x * 4 / 5;
        s32 delta = eye_offset(v);
        x += right ? -delta : 2 * delta;
        v->x = (fx32)x;
    }
}

static inline void unpack_span(u8 *dst, const u8 *src, u32 count)
{
    for (u32 i = 0; i < count; ++i) {
        u32 pixel;
        memcpy(&pixel, src + i * 4, 4);
        pixel = __builtin_bswap32(pixel);
        memcpy(dst + i * 4, &pixel, 4);
    }
}

void ctr_unpack_eye(G3dTarget *t, const unsigned char *abgr, int right)
{
    u8 *center = right ? right_frame : t->rgba;
    for (u32 y = 0; y < H; ++y) {
        const u8 *src = abgr + y * CTR_WIDTH * 4;
        u8 *sides = margins[right] + y * SIDES * 4;
        unpack_span(sides, src, B);
        unpack_span(center + y * W * 4, src + B * 4, W);
        unpack_span(sides + B * 4, src + (B + W) * 4, B);
    }
    if (!right) left_frame = center;
}

void ctr_keep_eye(G3dTarget *t, int right)
{
    /* Compact the final left image in place for g3d_hw_frame(). The next
     * swap always clears this target before drawing. */
    u8 *center = right ? right_frame : t->rgba;
    for (u32 y = 0; y < H; ++y) {
        const u8 *src = t->rgba + y * CTR_WIDTH * 4;
        u8 *dst = margins[right] + y * SIDES * 4;
        memcpy(dst, src, B * 4);
        memcpy(dst + B * 4, src + (B + W) * 4, B * 4);
        memmove(center + y * W * 4, src + B * 4, W * 4);
    }
    if (!right) left_frame = center;
}

/* Use Eidos' six-bit display stage for the outer strips and the right eye.
 * The regular left compose still runs once, with the original DS inputs. */
static void compose(G2dFrameDesc *desc, u8 *out, u32 width, u32 mb)
{
    u32 mode = mb >> 14;
    /* Only the ordinary DS composition feeds display captures. The two
     * extra views need six-bit output solely for master brightness. */
    if (!(mb & 31) || (mode != 1 && mode != 2)) desc->out6 = NULL;
    g2d_frame_compose_desc(desc, width, H, out);
    if (desc->out6) {
        u8 lut[64];
        for (int i = 0; i < 64; ++i) {
            u8 c[3] = {(u8)i, (u8)i, (u8)i};
            g2d_master_bright6(c, mb & 31, mode == 1);
            lut[i] = g2d_c6to8(c[0]);
        }
        for (u32 i = 0; i < width * H; ++i) {
            for (int k = 0; k < 3; ++k) out[4*i+k] = lut[desc->out6[3*i+k]];
        }
    }
}

#include "bgfx.inc"

/* In an unblended BG0-only span a nonzero GX alpha selects the GX color.
 * Otherwise palette entry zero is visible. Write directly at LCD stride,
 * avoiding both the general layer walk and the following row shuffle. */
static void plain_span(u8 *dst, const u8 *src, u32 n, u32 back)
{
    for (u32 x = 0; x < n; x++) {
        u32 pixel;
        memcpy(&pixel, src + x * 4, 4);
        pixel = pixel >> 24 ? pixel | 0xff000000u : back;
        memcpy(dst + x * 4, &pixel, 4);
    }
}

static int only_3d(const G2dFrameDesc *desc)
{
    const G2dWindows *win = desc->windows;
    if (desc->n_objs || desc->n_abgs || desc->n_rasters) return 0;
    if (win && (win->win0.enabled || win->win1.enabled || win->obj_enabled)) return 0;
    for (u32 i = 0; i < desc->n_bgs; i++)
        if (desc->bgs[i].enabled) return 0;
    return 1;
}

/* Mirror the entry guard below. An active held frame still needs both
 * its margins and its other eye even after GPU submission has finished. */
int ctr_tempo_has_eye(const u8 *rgba)
{
    return active && left_frame && rgba==left_frame;
}

void ctr_compose_eye(const G2dFrameDesc *desc, const u8 *output, u32 brightness)
{
    static u8 strips[H * SIDES * 4];
    if (!desc->g3d || !ctr_tempo_has_eye(desc->g3d->rgba)) return;

    /* A window that masks BG0 at a screen boundary is a screen-space
     * effect. Do not expose the world past that boundary during wipes. */
    for (u32 y = 0; y < H; ++y) {
        if (!(g2d_window_mask(desc->windows, 0, y) &
              g2d_window_mask(desc->windows, W-1, y) & 1)) return;
    }

    G2dLayer3d layer = *desc->g3d;
    const G2dBlend *bl = desc->blend;
    const int weather = weather_pixels && ctr_weather_active();
    int plain = !weather && !ctr_bgfx_active() &&
                layer.enabled && !layer.hofs && layer.height == H && layer.width == W &&
                !((brightness & 31) && (brightness & 0xc000)) &&
                (!bl || (bl->effect <= G2D_BLEND_ALPHA && !(bl->second & G2D_LAYER_BD)));
    int direct_right = plain && active == 2 && only_3d(desc);
    if (active == 2 && !direct_right) {
        /* The right center uses the very same BG, OBJ, priority and blend
         * tables. Do not send input, rerun VBlank or recapture VRAM. */
        G2dFrameDesc right = *desc;
        layer.rgba = right_frame;
        right.g3d = &layer;
        right.blend_over_3d = NULL;
        right.zero6 = NULL;
        compose(&right, display[1], W, brightness);
        for (int y = H - 1; y >= 0; --y) {
            memmove(display[1] + (y * CTR_WIDTH + B) * 4,
                    display[1] + y * W * 4, W * 4);
        }
    }
    if (plain) {
        const G2dPalette *pal = desc->backdrop_pal;
        u32 back = 0xffff00ffu;
        if (pal && pal->count) {
            const G2dColor *c = pal->colors;
            back = 0xff000000u | c->r | ((u32)c->g << 8) | ((u32)c->b << 16);
        }
        for (int eye = 0; eye < active; ++eye) {
            for (u32 y = 0; y < H; ++y) {
                const u8 *row = margins[eye] + y * SIDES * 4;
                u8 *dst = display[eye] + y * CTR_WIDTH * 4;
                plain_span(dst, row, B, back);
                if (eye && direct_right)
                    plain_span(dst + B * 4, right_frame + y * W * 4, W, back);
                plain_span(dst + (W + B) * 4, row + B * 4, B, back);
            }
        }
        pending = output;
        return;
    }
    /* Keep regular menus and dialogue in the central image. An active
     * weather task can add its own sprite layer to these two strips. */
    G2dFrameDesc sides = {0};
    if (weather) {
        sides.objs=&weather_obj;
        sides.n_objs=1;
    }
    sides.g3d = &layer;
    sides.backdrop_pal = desc->backdrop_pal;
    sides.blend = desc->blend;
    sides.out6 = desc->out6;
    layer.width = SIDES;
    for (int eye = 0; eye < active; ++eye) {
        layer.rgba = margins[eye];
        if (!ctr_bgfx_sides(desc, layer.rgba, strips, brightness))
            compose(&sides, strips, SIDES, brightness);
        for (u32 y = 0; y < H; ++y) {
            const u8 *src = strips + y * SIDES * 4;
            u8 *dst = display[eye] + y * CTR_WIDTH * 4;
            memcpy(dst, src, B * 4);
            memcpy(dst + (W + B) * 4, src + B * 4, B * 4);
        }
    }
    pending = output;
}

void ctr_present_eye(const u8 *top)
{
    visible = top && pending == top ? active : 0;
    pending = NULL;
    if (!visible) return;
    for (u32 y = 0; y < H; ++y)
        memcpy(display[0] + (y * CTR_WIDTH + B) * 4, top + y * W * 4, W * 4);
}
