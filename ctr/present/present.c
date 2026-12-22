/* Native 3DS presentation for Eidos' software screens. All calls run on
 * the Eidos frame thread. NDSP only consumes completed PCM buffers. */
#include "present.h"
#include "../telemetry.h"
#include "../system/soundfast/voices.h"
#include "../system/crest.h"
#include "../system/cadence.h"
#include "../system/sprint.h"
#include "../system/prism.h"
#include "../system/stridepan.h"

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __3DS__
#include "gx/lcd.h"
/* Eidos u32 is unsigned int, distinct from libctru's u32. */
extern int bw_overlay_is_loaded(unsigned id);
#endif

/* One DS frame takes 560190 clocks with the system clock at 1/8 of the
 * 3DS tick counter. The tick counter keeps this rate in New 3DS mode. */
#define FRAME_TICKS (560190ull * 8)
#define WIDE_COMBO (KEY_L | KEY_R | KEY_X)
#define EXIT_COMBO (KEY_START | KEY_SELECT)
/* Test builds compare both scenery renderers in place. */
#define SCENERY_COMBO (KEY_L | KEY_R | KEY_Y)
#define SOUND_COMBO (KEY_L | KEY_R | KEY_B)

/* The source is reused by Eidos, so addresses alone cannot tell us when
 * pixels changed. Track which physical backbuffers contain this image. */
static u32 lower_image[256 * 192];
static u32 *lower_valid[2];
static unsigned lower_misses;
static const u8 *cached_lower;
static unsigned cached_version, matched_version;
static const unsigned *cached_bands;
static void ctr_reset_bands(void);

void ctr_present_lower(const unsigned char *pixels, unsigned version, const unsigned *bands)
{
    cached_lower = pixels;
    cached_version = version;
    cached_bands = bands;
}

/* An empty file named "diagnostics" in the game directory enables these
 * captures. Fixed names bound storage across repeated runs. boot.log lists
 * exactly which files belong to the current run. */
static struct {
    bool checked, enabled, due, content, wide, stereo, half_rate, measure, battle;
    unsigned frame, shown;
    u64 started;
} diag;

static bool file_switch(const char *name)
{
    FILE *fp = fopen(name, "rb");
    if (!fp) return false;
    fclose(fp);
    return true;
}
#if defined(__3DS__) || defined(CTR_TEST_GRAPHICS)
#include "graphics.inc"
unsigned ctr_water_tick;
#endif
#ifdef __3DS__
int ctr_wants_pixels(void) { return diag.enabled && (diag.due || !diag.wide); }
int ctr_lower_covered(void)
{
    return page.idle && (difficulty.open || page.open) && !ctr_wants_pixels();
}
extern int pica_lcd_field(void *, void *);
extern int pica_try_lcd_field(void *, void *);
extern int ctr_encounter_view(const u8 *, const u8 **, const u8 **);
#endif

#ifdef CTR_BENCHMARK
#include "benchmark.inc"
#endif

static void diag_tick(u64 now)
{
    if (!diag.measure) return;
    if (!diag.frame) diag.started = now;
    unsigned f = ++diag.frame;
    diag.due = diag.enabled && (f == 60 || f == 180 || f == 360 ||
               (f >= 600 && f <= 2400 && f % 300 == 0) ||
               (f > 2400 && f <= 6000 && f % 600 == 0) ||
               f == 7000 || f == 8200 || f == 8600 || f == 10600 ||
               f == 11500 || f == 13000 || f == 14700 || f == 15900);
#ifdef __3DS__
    if (diag.enabled) {
        static int trace = -1;
        if (trace<0) trace=file_switch("traceviews");
        if (trace && f>=4100 && f<=4650 && f%10==0) diag.due=true;
    }
#endif
    if (f > 1 && (f - 1) % 300 == 0) {
        u64 dt = now - diag.started;
        unsigned ms = (unsigned)(dt * 1000 / SYSCLOCK_ARM11);
#ifdef __3DS__
#ifdef CTR_BENCHMARK
        ctr_stats(f-1,diag.shown,ms,0);
        benchmark_report(f-1);
#else
        ctr_stats(f-1,diag.shown,ms,(unsigned)(osGet3DSliderState()*100));
#endif
#else
        fprintf(stderr, "CTR frame %u, %u of last 300 shown in %u ms, slider %u%%\n",
                f - 1, diag.shown, ms, (unsigned)(osGet3DSliderState() * 100));
#endif
        diag.started = now;
        diag.shown = 0;
    }
}

static int has_content(const u8 *buf)
{
    for (unsigned i = 1; i < 256 * 192; i += 31) {
        if (memcmp(buf, buf + i * 4, 3)) return 1;
    }
    return 0;
}

static void save_rgba(const char *tag, const char *side, const u8 *buf, unsigned width)
{
    if (!buf) return;
    char path[48];
    snprintf(path, sizeof(path), "ctr-%s-%s.rgba", tag, side);
    FILE *out = fopen(path, "wb");
    unsigned height = width==400 ? 240 : 192;
    size_t size = width * height * 4;
    int ok = out && fwrite(buf, 1, size, out) == size;
    if (out && fclose(out) != 0) ok = 0;
    fprintf(stderr, "CTR frame %u %s %s %ux%u\n", diag.frame,
            ok ? "saved" : "failed", path, width, height);
}

#ifdef __3DS__
void ctr_native_capture(int right, const unsigned char *pixels)
{
    if (!diag.enabled || !diag.due) return;
    char tag[16];
    snprintf(tag,sizeof(tag),"%06u",diag.frame);
    save_rgba(tag,right ? "native-right" : "native-left",pixels,400);
}
#endif

static void diag_capture(const u8 *top, const u8 *bottom, const u8 *left, const u8 *right)
{
#ifdef __3DS__
    static int trace = -1;
    if (trace<0) trace=file_switch("traceviews");
    if (trace && diag.frame>=4000 && diag.frame<=4800) {
        extern unsigned bw_io_read32(unsigned);
        extern unsigned short bw_io_read16(unsigned);
        fprintf(stderr,"View %u %d %d dc %08x bright %04x blend %08x cap %08x pow %04x scroll %08x\n",
                diag.frame, left!=NULL, right!=NULL, bw_io_read32(0x04000000),
                bw_io_read16(0x0400006c),bw_io_read32(0x04000050),bw_io_read32(0x04000064),
                bw_io_read16(0x04000304),bw_io_read32(0x04000010));
    }
#endif
    const char *tags[4];
    char scheduled[16];
    unsigned count = 0;
    if (!diag.shown && diag.frame == 1)
        fprintf(stderr, "CTR frame 1 presented\n");
    diag.shown++;
    if (!diag.content && (has_content(top) || has_content(bottom))) {
        diag.content = true;
        tags[count++] = "first";
    }
    if (!diag.wide && left) {
        diag.wide = true;
        tags[count++] = "wide";
    }
    if (!diag.stereo && right) {
        diag.stereo = true;
        tags[count++] = "stereo";
    }
    if (diag.due) {
        snprintf(scheduled, sizeof(scheduled), "%06u", diag.frame);
        tags[count++] = scheduled;
    }
    for (unsigned i = 0; i < count; ++i) {
        save_rgba(tags[i], "top", top, 256);
        save_rgba(tags[i], "bottom", bottom, 256);
        save_rgba(tags[i], "left", left, 320);
        save_rgba(tags[i], "right", right, 320);
    }
}

static int touch_pixel(unsigned value, unsigned size)
{
    /* Match the centres sampled in blit(), including the repeated pixel. */
    return (int)(((value < size ? value : size - 1) * 4 + 2) / 5);
}

#include "cadence.inc"

#if defined(__3DS__) && defined(__arm__)
extern unsigned ctr_home_park(unsigned *idle, unsigned *other);
extern unsigned ctr_home_reopen(void);
static bool home_suspended;

/* Do not let FS_ReadFile interpret a temporarily detached stream as a
 * memory-backed file. APT must still process Close and lid events if
 * the SD card isn't ready yet. */
static bool home_resume(void)
{
    bool warned = false;
    for (;;) {
        unsigned missing = ctr_home_reopen();
        if (!missing) break;
        if (!warned) fprintf(stderr, "CTR HOME waiting for %u game archives\n", missing);
        warned = true;
        svcSleepThread(100000000);
        if (!aptMainLoop()) return false;
    }
    home_suspended = false;
    fprintf(stderr, "CTR HOME game archives restored\n");
    return true;
}
#endif

/* The Trainer Card badge view mixes GX and OBJ on the touch screen.
 * On hardware its first composite can stay black. Keep both sides on
 * the ordinary compositor and lower framebuffer path, even during a
 * handoff between the badge view (110) and profile (111). */
static bool paired_menu_overlay(void)
{
    if (bw_overlay_is_loaded(110) || bw_overlay_is_loaded(111)) return false;
    return bw_overlay_is_loaded(91) || bw_overlay_is_loaded(131) ||
           bw_overlay_is_loaded(70) || bw_overlay_is_loaded(67) ||
           bw_overlay_is_loaded(211) || bw_overlay_is_loaded(174);
}

/* The field draws a new view on every other update. The menus drawn by the
 * GPU leave most of an update free, so show each one, as in battle. A file
 * named menus30 keeps the old pace. */
static bool menu_pace(void)
{
    static int allowed=-1;
    if (!paired_menu_overlay()) return false;
    if (allowed<0) allowed=!file_switch("menus30");
    return allowed;
}

int ctr_present_poll(CtrInput *input)
{
    cached_lower = NULL;
    static u64 deadline, exit_since;
    static unsigned skipped;
    static bool wide_latched;

#if defined(__3DS__) && defined(__arm__)
    if (CTR_SPRINT_ACTIVE) {
        extern void ctr_flush_load_events(void);
        ctr_flush_load_events();
    }
#endif
    if (!aptMainLoop()) return 0;
#if defined(__3DS__) && defined(__arm__)
    if (home_suspended) {
        if (!home_resume()) return 0;
        deadline = exit_since = 0;
        skipped = 0;
        cadence.last_shown = cadence.draw_start = cadence.lead = 0;
    }
#endif
    if (!diag.checked) {
        diag.checked = true;
        const bool old=cadence_old_3ds();
        cadence.old=old;
#if defined(__3DS__) && defined(__arm__)
        ctr_sprint_old=old;
#endif
#ifdef CTR_BENCHMARK
        diag.enabled=false;
        diag.half_rate=diag.measure=true;
        memcpy(page.value,graphics_defaults,ROWS);
        graphics_set();
#else
        cadence_init(old);
#if defined(__3DS__) || defined(CTR_TEST_GRAPHICS)
        graphics_init();
#endif
#endif
#ifdef __3DS__
        ctr_collect = diag.measure;
#endif
        if (diag.enabled) fprintf(stderr, "CTR diagnostics enabled, reached the frame loop\n");
        if (diag.measure && diag.half_rate)
            fprintf(stderr, "CTR 30 fps field target, 60 fps battle target\n");
    }
    /* Wait on the absolute DS clock even on ticks with no buffer swap.
     * Otherwise a fast scene at half refresh would run the game twice as fast.
     * Poll the pad after sleeping so input is as current as possible. */
    const bool was_paired=cadence.paired;
    if (deadline) {
        u64 before = svcGetSystemTick();
        u64 wake=deadline;
        if (CTR_CADENCE_ACTIVE && diag.half_rate && (!cadence.full || cadence.paired))
            wake=cadence_wake(before,deadline,skipped);
#ifdef __3DS__
        /* Let the streaming code use at most one chunk of genuine slack.
         * SD latency varies, so never sleep against the old timestamp. */
        if (before < wake && wake-before <= 2*FRAME_TICKS &&
            wake-before >= SYSCLOCK_ARM11/250) {
            extern void ctr_prefetch_idle(void);
            ctr_prefetch_idle();
            before = svcGetSystemTick();
        }
#endif
        if (diag.half_rate && before < wake && wake-before <= 2*FRAME_TICKS)
            svcSleepThread((wake-before)*1000000000ull/SYSCLOCK_ARM11);
    }
    hidScanInput();
    u32 keys = hidKeysHeld();
    u64 now = svcGetSystemTick();
    *input = (CtrInput){0};
#if defined(__3DS__) && defined(__arm__)
    if (ctr_netlaunch && !(diag.frame&31u)) ctr_link_tick();
#endif
    diag_tick(now);
#ifdef CTR_BENCHMARK
    if (diag.frame>8400) {
        ctr_event("benchmark end",ctr_bench_reference,diag.frame-1);
        return 0;
    }
    /* Keep the emergency exit. Discard all other physical input. */
    keys=(keys&EXIT_COMBO)==EXIT_COMBO ? EXIT_COMBO : 0;
#endif
    /* The field swaps every other tick. Battles draw a new view on each
     * tick. Check the resident battle core as well as the effect overlay,
     * which can also be loaded outside the fight. Keep one clock through
     * both transitions so neither the game nor its audio speeds up. */
    bool battle = bw_overlay_is_loaded(93) && bw_overlay_is_loaded(94) &&
                  bw_overlay_is_loaded(95);
    const bool transition=battle != diag.battle;
    if (transition) {
        diag.battle = battle;
#ifdef __3DS__
        if (diag.measure) ctr_event("battle active", battle, diag.frame);
#endif
    }

    const bool full=battle || menu_pace();
    const bool pace_change=full != cadence.full;

    /* Keep the game's L+R+Start+Select soft reset available. */
    if ((keys & (EXIT_COMBO | KEY_L | KEY_R)) == EXIT_COMBO) {
        if (!exit_since) exit_since = now;
        if (now - exit_since >= 2ull * SYSCLOCK_ARM11) return 0;
        keys &= ~EXIT_COMBO;
    } else {
        exit_since = 0;
    }
    if ((keys & WIDE_COMBO) == WIDE_COMBO) {
        input->toggle_wide = !wide_latched;
        wide_latched = true;
    }
    if (!(keys & WIDE_COMBO)) wide_latched = false;
    if (wide_latched) keys &= ~WIDE_COMBO;
#ifdef __3DS__
    static bool scenery_latched;
    if ((keys & SCENERY_COMBO) == SCENERY_COMBO) {
        if (!scenery_latched) {
            pica_object_mode = !pica_object_mode;
            ctr_async = ctr_title_fast = ctr_rooms = ctr_effects = pica_object_mode;
            ctr_event("scenery renderer", pica_object_mode, diag.frame);
        }
        scenery_latched = true;
    }
    if (!(keys & SCENERY_COMBO)) scenery_latched = false;
    if (scenery_latched) keys &= ~SCENERY_COMBO;
    static bool sound_latched;
    if ((keys & SOUND_COMBO) == SOUND_COMBO) {
        if (!sound_latched) {
            ctr_voice_mode = !ctr_voice_mode;
            ctr_event("sound chip", ctr_voice_mode, diag.frame);
        }
        sound_latched = true;
    }
    if (!(keys & SOUND_COMBO)) sound_latched = false;
    if (sound_latched) keys &= ~SOUND_COMBO;
#endif

    /* The low twelve bits are already in DS PAD order. The Circle Pad
     * uses the same directional order, starting at bit 28 instead of 4. */
    input->buttons = (keys & 0xfff) | ((keys >> 24) & 0xf0);
    if (keys & KEY_TOUCH) {
        touchPosition pos;
        hidTouchRead(&pos);
        input->touch = 1;
        input->touch_x = touch_pixel(pos.px, 320);
        input->touch_y = touch_pixel(pos.py, 240);
    }
    float slider = osGet3DSliderState();
    input->depth = !(slider > 0) ? 0 : slider >= 1 ? 100 : (unsigned)(slider * 100 + 0.5f);
#ifdef CTR_BENCHMARK
    input->buttons=benchmark_buttons(diag.frame-1);
    input->depth=0;
#endif
#if defined(__3DS__) || defined(CTR_TEST_GRAPHICS)
    graphics_poll(input);
    if (ctr_water) ++ctr_water_tick;
#endif

    /* Input, logic, GX swaps, display captures and audio still run on every
     * tick. Skip at most two presentations even if a scene is badly behind. */
    if (CTR_CADENCE_ACTIVE && diag.measure && diag.frame%300==1) now=svcGetSystemTick();
    const bool reset_clock=!deadline || now > deadline + 12 * FRAME_TICKS;
    if (reset_clock || transition || pace_change) {
#if defined(__3DS__) && !defined(CTR_BENCHMARK)
        cadence_scene(full,!battle || ctr_qol_battle());
#else
        cadence_scene(full,false);
#endif
    }
    if (reset_clock) {
        deadline = now;
        skipped = 0;
        cadence.lead=0;
        lower_valid[0] = lower_valid[1] = NULL;
        lower_misses = 0;
        ctr_reset_bands();
    }
    if (CTR_SPRINT_ACTIVE && transition) {
        /* The previous tick loaded or released the battle modules.
         * Present the first new view, keeping at most one update of debt
         * so we don't merge module setup and subsequent asset reads. */
        if (now>deadline+FRAME_TICKS) deadline=now-FRAME_TICKS;
        cadence.lead=cadence.draw_start=0;
        input->skip=false;
    } else if (CTR_CADENCE_ACTIVE)
        input->skip=cadence_skip(now,deadline,skipped,full);
    else
        input->skip = !diag.due && skipped < 2 &&
            ((diag.half_rate && !battle && !skipped) || now >= deadline + FRAME_TICKS);
#ifdef __3DS__
    if (diag.measure && was_paired!=cadence.paired)
        ctr_event("battle paired",cadence.paired,diag.frame);
    /* A normal half-rate field tick can supply the next displayed frame.
     * Defer on a catch-up skip or during a full-rate battle instead. */
    ctr_late_skip=input->skip && (battle || (!skipped && now>=deadline+FRAME_TICKS));
#else
    (void)was_paired;
#endif
    skipped = input->skip ? skipped + 1 : 0;
    if (skipped == 2 && now > deadline + 3 * FRAME_TICKS)
        deadline = now - 3 * FRAME_TICKS;
    deadline += FRAME_TICKS;
    return 1;
}

/* Eidos pixels have the byte order R,G,B,A. The PDC reads a little-endian
 * packed 0xRRGGBBAA word. GCC uses one load and REV on ARM11. */
static inline u32 pixel(const u8 *src)
{
    u32 rgba;
    memcpy(&rgba, src, sizeof(rgba));
    return __builtin_bswap32(rgba);
}

/* The screens are rotated 90 degrees. Expand each block of 4x4 source
 * pixels to 5x5 while transposing. With a 320x192 source the top is filled
 * edge-to-edge. Original 256x192 scenes have 40 black columns per side.
 * The bottom is always 256x192 mapped to 320x240. */
static inline __attribute__((always_inline)) void blit_rows(u32 *dst, const u8 *src,
    unsigned width, unsigned border, unsigned first, unsigned end)
{
    if (border) {
        memset(dst, 0, border * 240 * sizeof(*dst));
        memset(dst + (400 - border) * 240, 0, border * 240 * sizeof(*dst));
        dst += border * 240;
    }
    const unsigned pitch = width * 4;
    for (unsigned x = 0; x < width; x += 4) {
        for (unsigned y = first; y < end; ++y) {
            const u8 *row = src + x * 4 + y * 4 * pitch;
            #pragma GCC unroll 4
            for (unsigned col = 0; col < 4; ++col) {
                const u8 *p = row + col * 4;
                u32 *out = dst + (235 - 5*y) + (col + (col == 3)) * 240;
                const u32 a = pixel(p + 3 * pitch), b = pixel(p + 2 * pitch);
                const u32 c = pixel(p + pitch), d = pixel(p);
                out[0] = a;
                out[1] = out[2] = b;
                out[3] = c;
                out[4] = d;
                if (col == 2) {
                    out[240] = a;
                    out[241] = out[242] = b;
                    out[243] = c;
                    out[244] = d;
                }
            }
        }
        dst += 5 * 240;
    }
}

static void blit(u32 *dst, const u8 *src, unsigned width, unsigned border)
{
    blit_rows(dst,src,width,border,0,48);
}

#include "bands.inc"

#if defined(__3DS__) && defined(__arm__)
#include "home.inc"
static aptHookCookie home_cookie;

static void home_transition(APT_HookType type, void *arg)
{
    /* Re-park any streams already restored if HOME is pressed during
     * an SD retry. Already detached slots are skipped by ctr_home_park. */
    if (type == APTHOOK_ONSUSPEND) {
        gx_lcd_settle();
        unsigned idle, other;
        unsigned live = ctr_home_park(&idle, &other);
        home_suspended = true;
        fprintf(stderr, "CTR HOME released %u active, %u idle, %u other game slots remain\n",
                live, idle, other);
    }
    home_hook(type, arg);
}

static void home_close(void)
{
    aptUnhook(&home_cookie);
}

void ctr_present_home_init(void)
{
    /* Hooks run newest first. Register before C3D_Init so Citro3D can
     * finish its command queue before we read the displayed frame. */
    aptHook(&home_cookie, home_transition, NULL);
    atexit(home_close);
}
#endif

static bool update_lower(u32 *dst, const u8 *src)
{
    /* Only a verified sub-engine snapshot has a version. A native menu
     * or a normal software frame still goes through the pixel comparison. */
    const unsigned version = src == cached_lower ? cached_version : 0;
    if (CTR_CREST_ACTIVE) {
        lower_valid[0]=lower_valid[1]=NULL;
        lower_misses=matched_version=0;
#if defined(__3DS__) || defined(CTR_TEST_GRAPHICS)
        if (src==(const u8 *)lower_panel && panel_display_bands)
            return ctr_update_bands(dst,src,panel_display_bands);
#endif
        return ctr_update_bands(dst,src,version ? cached_bands : NULL);
    }
    ctr_reset_bands();
    const bool same = version && version == matched_version;
    matched_version = version;
    /* Animated menus can make the snapshot more expensive than the blit.
     * After four consecutive writes, use plain blits for twelve frames. */
    if (lower_misses >= 4) {
        if (++lower_misses >= 16) {
            lower_misses = 0;
            lower_valid[0] = lower_valid[1] = NULL;
        }
        blit(dst, src, 256, 0);
        return true;
    }
    if (!lower_valid[0] || (!same && !lower_matches(src,0,256*192))) {
        memcpy(lower_image, src, sizeof(lower_image));
        lower_valid[0] = dst;
        lower_valid[1] = NULL;
    } else {
        if (dst == lower_valid[0] || dst == lower_valid[1]) {
            lower_misses = 0;
            return false;
        }
        lower_valid[1] = lower_valid[0];
        lower_valid[0] = dst;
    }
    ++lower_misses;
    blit(dst, src, 256, 0);
    return true;
}

#ifdef __3DS__
static bool lcd_queued, layers_queued;
static unsigned retry_views;
static int gx_enabled=-1;

/* Called from the direct scene before ending its command list. Never
 * wait for a display latch here. The later submit path handles a busy
 * screen or a depth change between preparing and displaying a scene. */
int ctr_prism_buffers(unsigned views,void **left,void **right)
{
#ifdef CTR_LAB
    if (title_panel_visible()) return 0;
#endif
    extern unsigned eidos3ds_depth;
    gx_lcd_settle();
    if (!CTR_PRISM_ACTIVE || lcd_queued || retry_views || ctr_wants_pixels() ||
        (views!=1 && !(views==2 && eidos3ds_depth)) ||
        gspIsPresentPending(GSP_SCREEN_TOP)) return 0;
    if (gx_enabled<0) gx_enabled=!file_switch("cpulcd");
    if (!gx_enabled) return 0;
    gfxSet3D(views==2);
    *left=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL);
    *right=views==2 ? gfxGetFramebuffer(GFX_TOP,GFX_RIGHT,NULL,NULL) : NULL;
    return *left && (views==1 || *right);
}

/* Top and bottom have separate pending bits and separate buffer pairs.
 * The first LCD transfer can run while the lower swap is still pending. */
static void wait_screen(unsigned screen, GSPGPU_Event event)
{
    u64 start=CTR_START();
    while (gspIsPresentPending(screen))
        gspWaitForEvent(event,false);
    CTR_END(METRIC_SWAP,start);
}

#ifdef __arm__
#include "gx/menu.h"
int ctr_menu_allowed(void)
{
    if (!CTR_PRISM_ACTIVE || lcd_queued || retry_views || cached_lower || page.idle ||
        ctr_wants_pixels() ||
#ifdef CTR_LAB
        title_panel_visible() ||
#endif
        !paired_menu_overlay()) return 0;
    if (gx_enabled<0) gx_enabled=!file_switch("cpulcd");
    static int layers=-1;
    if (layers<0) layers=!file_switch("cpulayers");
    return gx_enabled && layers;
}

int ctr_menu_submit(MenuLayers *p,unsigned upper,unsigned vertices)
{
    gx_lcd_settle();
    wait_screen(GSP_SCREEN_TOP,GSPGPU_EVENT_VBlank0);
    wait_screen(GSP_SCREEN_BOTTOM,GSPGPU_EVENT_VBlank1);
    gfxSet3D(false);
    void *top=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL);
    void *bottom=gfxGetFramebuffer(GFX_BOTTOM,GFX_LEFT,NULL,NULL);
    if (!gx_menu_draw(p,upper,vertices,top,bottom)) return 0;
    lcd_queued=layers_queued=true;
    /* Neither software backbuffer snapshot covers the two GPU transfers. */
    ctr_reset_bands();
    lower_valid[0]=lower_valid[1]=NULL;
    lower_misses=matched_version=0;
    if (ctr_collect) for (unsigned i=0;i<2;++i) {
        ++ctr_layers_drawn[i];
        ctr_layers_drawn[2]+=p[i].uploads;
        ctr_layers_drawn[3]+=!p[i].uploads;
        ctr_layers_drawn[4]+=1+2*p[i].dual+p[i].rolling+p[i].objects+p[i].gx;
        ctr_layers_drawn[5]+=p[i].flushed_tiles;
        ctr_layers_drawn[6]+=p[i].flush_calls;
        ctr_layers_drawn[7]+=p[i].sprite_only;
        ctr_layers_drawn[8]+=!!p[i].master;
    }
    return 1;
}
#endif

/* The title draws both LCDs from textures, in the scene's own GPU frame
 * when both buffers are free by then. */
int ctr_title_allowed(void)
{
#ifdef CTR_LAB
    if (title_panel_visible()) return 0;
#endif
    if (gx_enabled<0) gx_enabled=!file_switch("cpulcd");
    return gx_enabled && CTR_PRISM_ACTIVE && !lcd_queued && !retry_views && !page.idle &&
           !diag.due && (!diag.enabled || diag.content);
}

int ctr_title_buffers(void **top,void **bottom,int wait)
{
    gx_lcd_settle();
    if (wait) {
        wait_screen(GSP_SCREEN_TOP,GSPGPU_EVENT_VBlank0);
        wait_screen(GSP_SCREEN_BOTTOM,GSPGPU_EVENT_VBlank1);
    } else if (gspIsPresentPending(GSP_SCREEN_TOP) || gspIsPresentPending(GSP_SCREEN_BOTTOM))
        return 0;
    gfxSet3D(false);
    *top=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL);
    *bottom=gfxGetFramebuffer(GFX_BOTTOM,GFX_LEFT,NULL,NULL);
    return *top && *bottom;
}

unsigned ctr_title_frames;
void ctr_title_queued(void)
{
    lcd_queued=layers_queued=true;
    ctr_reset_bands();
    lower_valid[0]=lower_valid[1]=NULL;
    lower_misses=matched_version=0;
    if (ctr_collect) ++ctr_title_frames;
}

/* Called after reading the new capture, before packing it into VRAM.
 * A NULL source permits only the previous GPU image. If it is missing,
 * keep the CPU conversion, including diagnostics and cpulcd launches. */
int ctr_present_queue_history(void)
{
#ifdef CTR_LAB
    if (title_panel_visible()) return 0;
#endif
    if (gx_enabled<0) gx_enabled=!file_switch("cpulcd");
    gx_lcd_settle();
    if (!gx_enabled || diag.due || (diag.enabled && !diag.content) || lcd_queued ||
        gspIsPresentPending(GSP_SCREEN_TOP))
        return 0;
    gfxSet3D(false);
    void *left=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL);
    lcd_queued=gx_lcd_submit(NULL,NULL,256,left,NULL);
    if (lcd_queued && ctr_collect) ++ctr_history_frames;
    return lcd_queued;
}

/* Only the upper buffer is accessed here. Keep the view latched if either
 * its previous swap or the scene draw is still in flight. */
static void try_view(void)
{
    gx_lcd_settle();
    if (gspIsPresentPending(GSP_SCREEN_TOP)) return;
    const bool stereo = retry_views == 2;
    gfxSet3D(stereo);
    void *left = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    void *right = stereo ? gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, NULL, NULL) : NULL;
    lcd_queued = pica_try_lcd_field(left,right);
    if (lcd_queued) retry_views=0;
}

void ctr_present_queue_view(int views)
{
#ifdef CTR_LAB
    if (title_panel_visible()) return;
#endif
    extern unsigned eidos3ds_depth;
    if (lcd_queued || (views != 1 && !(views == 2 && eidos3ds_depth))) return;
    retry_views=views;
    try_view();
}
#endif

void ctr_present_draw(const unsigned char *top, const unsigned char *bottom,
                      const unsigned char *left, const unsigned char *right)
{
    /* Don't overwrite a front buffer until GSP has latched our last swap.
     * The rest of the game can run while the swap is pending. */
#ifdef __3DS__
    gx_lcd_settle();
    if (ctr_encounter_view(top,&left,&right) && ctr_collect) ++ctr_encounter_frames;
    /* When neither the early transfer nor an audio retry could submit
     * the top image, use the last chance before blocking on that draw.
     * The bottom buffer is independent, but must already be latched.
     * Keep capture, paired LCDs, native panels and title on their paths. */
    u32 *prepared=NULL;
    if (retry_views && !lcd_queued && !page.idle && !ctr_wants_pixels()
#ifdef CTR_LAB
        && !title_panel_visible()
#endif
        && CTR_PRISM_ACTIVE) {
        u64 start=CTR_START();
        try_view();
        /* This retry is inside METRIC_PRESENT. METRIC_QUEUE belongs
         * to the earlier compositor phase and is added separately. */
        CTR_END(METRIC_LATE,start);
        if (!lcd_queued && !gspIsPresentPending(GSP_SCREEN_BOTTOM)) {
            start=CTR_START();
            prepared=(u32 *)gfxGetFramebuffer(GFX_BOTTOM,GFX_LEFT,NULL,NULL);
            panel_source_bands=cached_lower && cached_version ? cached_bands : NULL;
            const u8 *pixels=graphics_lower(cached_lower ? cached_lower : bottom);
            if (prepared && update_lower(prepared,pixels))
                GSPGPU_FlushDataCache(prepared,320*240*sizeof(*prepared));
            CTR_END(METRIC_LOWER,start);
        }
    }
    retry_views=0;
    wait_screen(GSP_SCREEN_TOP,GSPGPU_EVENT_VBlank0);
#else
    while (gspIsPresentPending(GSP_SCREEN_TOP) || gspIsPresentPending(GSP_SCREEN_BOTTOM))
        gspWaitForVBlank();
#endif
#ifdef CTR_LAB
    if (title_panel_visible()) {
        draw_title_panels();
        top=(const u8 *)lab_upper;
        left=right=NULL;
    }
#endif
    const bool stereo = left && right && left != right;
#ifdef __3DS__
    bool flipping=false;
    u64 shown=0;
#endif
    gfxSet3D(stereo);
    u32 *l = (u32 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    u32 *r = stereo ? (u32 *)gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, NULL, NULL) : NULL;
#ifdef __3DS__
    if (gx_enabled<0) gx_enabled=!file_switch("cpulcd");
    u64 lcd_start=CTR_START();
    bool menu_pair=layers_queued;
    layers_queued=false;
#ifdef __arm__
    /* A dense animation or fade has already invalidated both software
     * backbuffers. Keep sparse updates on the cheaper band path. Never
     * queue a lower transfer while its previous swap is pending. */
    if (CTR_PRISM_ACTIVE && CTR_CREST_ACTIVE && gx_enabled && !lcd_queued &&
        ctr_band_bypass && !left && !right && !cached_lower && !page.idle &&
        !gspIsPresentPending(GSP_SCREEN_BOTTOM) &&
#ifdef CTR_LAB
        !title_panel_visible() &&
#endif
        paired_menu_overlay()) {
        void *lower=gfxGetFramebuffer(GFX_BOTTOM,GFX_LEFT,NULL,NULL);
        menu_pair=gx_lcd_menu(top,bottom,l,lower);
        if (menu_pair) {
            --ctr_band_bypass;
            if (ctr_collect) ++ctr_menu_pairs;
        }
    }
#endif
    const bool gpu = menu_pair || lcd_queued || (gx_enabled &&
#ifdef CTR_LAB
        !title_panel_visible() &&
#endif
        (pica_lcd_field(l,r) ||
        gx_lcd_submit(left ? left : top, stereo ? right : NULL, left ? 320 : 256, l, r)));
    CTR_END(METRIC_LATE,lcd_start);
#endif
    if (cached_lower) bottom = cached_lower;
#if defined(__3DS__) || defined(CTR_TEST_GRAPHICS)
#ifdef __3DS__
    if (!prepared)
#endif
    {
        panel_source_bands=cached_lower && cached_version ? cached_bands : NULL;
        bottom = graphics_lower(bottom);
    }
#endif
#ifdef __3DS__
    wait_screen(GSP_SCREEN_BOTTOM,GSPGPU_EVENT_VBlank1);
#endif
    u32 *b = (u32 *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
#ifdef __3DS__
    if (gpu) {
        u64 lower_start=CTR_START();
        if (!menu_pair && b!=prepared && update_lower(b,bottom)) GSPGPU_FlushDataCache(b,320*240*sizeof(*b));
        CTR_END(METRIC_LOWER,lower_start);
        u64 finish_start=CTR_START();
        /* Let the GX queue swap when it is done. A capture reads the
         * buffers now, so it still waits here. */
        shown=gx_lcd_flipped();
        flipping=!diag.due && (!diag.enabled || diag.content) && gx_lcd_present(stereo);
        if (!flipping) gx_lcd_finish();
        CTR_END(METRIC_LCD,finish_start);
        lcd_queued=false;
    } else
#endif
    {
    blit(l, left ? left : top, left ? 320 : 256, left ? 0 : 40);
    if (stereo)
        blit(r, right, 320, 0);
    if (
#ifdef __3DS__
        b!=prepared &&
#endif
        update_lower(b, bottom)) {
        gfxFlushBuffers();
    } else {
        GSPGPU_FlushDataCache(l, 400 * 240 * sizeof(*l));
        if (stereo) GSPGPU_FlushDataCache(r, 400 * 240 * sizeof(*r));
    }
    }
#ifdef __3DS__
    if (!flipping)
#endif
    {
        gfxScreenSwapBuffers(GFX_TOP, stereo);
        gfxScreenSwapBuffers(GFX_BOTTOM, false);
    }
#if defined(__3DS__) && defined(__arm__)
    home_note(l, b, stereo);
#endif
    u64 submitted=svcGetSystemTick();
    if (CTR_SPRINT_ACTIVE) cadence.last_shown=submitted;
    cadence_submit(stereo);
#if defined(__3DS__) && defined(__arm__)
    if (ctr_collect) ++ctr_display_views[stereo ? 2 : left ? 1 : 0];
#endif
#if defined(__3DS__) && defined(__arm__)
    if (CTR_SPRINT_ACTIVE && ctr_sprint_pending && !diag.battle) {
        /* Wait for an actual field submission. A narrow display or a map
         * without the time effects overlay uses a bounded fallback. */
        int visible=left && bw_overlay_is_loaded(65);
        if (ctr_sprint_displayed(bw_overlay_is_loaded(21),visible) && diag.measure)
            ctr_event("field prefetch",visible,diag.frame);
    }
#endif
#ifdef CTR_BENCHMARK
    benchmark_submit(submitted);
#else
    if (CTR_STRIDEPAN_ACTIVE && diag.measure) {
#ifdef __3DS__
        /* A queued pair is timed when it was handed over, one draw later. */
        if (shown) stridepan_submit(shown);
        if (!flipping)
#endif
        stridepan_submit(submitted);
    }
#endif
    if (diag.enabled) diag_capture(top, bottom, left, stereo ? right : NULL);
    else if (diag.measure) ++diag.shown;
}

/* Nine chunks at 32768 Hz match the 70 ms queue Eidos uses for SDL. */
enum { CHUNK = 256, COUNT = 9 };
static ndspWaveBuf waves[COUNT];
static s16 *pcm;
#if defined(__3DS__) && !defined(CTR_NO_VOICES)
#include "voice.inc"
#else   /* host tests of the frame pacing: the stream alone */
static void voice_open(void) {}
static void voice_close(void) { ndspExit(); }
static void voice_mixing(unsigned i) { (void)i; }
static void voice_queued(void) {}
#endif

static void audio_close(void)
{
#ifdef CTR_BENCHMARK
    bench_audio=false;
#endif
    if (!pcm) return;
    ndspChnWaveBufClear(0);
    voice_close();
    linearFree(pcm);
    pcm = NULL;
}

static void audio_open(unsigned rate)
{
    Result rc = ndspInit();
    if (R_FAILED(rc)) {
        fprintf(stderr, "NDSP init failed (0x%08lx), continuing in silence\n", (unsigned long)rc);
        return;
    }
    pcm = linearAlloc(sizeof(*pcm) * 2 * CHUNK * COUNT);
    if (!pcm) {
        ndspExit();
        return;
    }
    atexit(audio_close);
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, (float)rate);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    float mix[12] = {1.0f, 1.0f};
    ndspChnSetMix(0, mix);
    for (unsigned i = 0; i < COUNT; ++i) {
        waves[i].data_pcm16 = pcm + i * 2 * CHUNK;
        waves[i].nsamples = CHUNK;
    }
    voice_open();
    if (diag.enabled) fprintf(stderr, "CTR NDSP ready at %u Hz\n", rate);
}

int ctr_present_audio(void (*mix)(short *, unsigned), unsigned rate)
{
    static bool tried;
    static unsigned next, stalled;
    if (!tried) {
        tried = true;
        audio_open(rate);
    }
    if (!pcm) return 0;
    /* Keep ARM7 alarms and sequencing on the game's thread. The DSP
     * owns each buffer between ndspChnWaveBufAdd and NDSP_WBUF_DONE. */
    unsigned filled = 0;
    for (; filled < COUNT; ++filled) {
        ndspWaveBuf *wave = &waves[next];
        u8 state = *(volatile u8 *)&wave->status;
        if (state != NDSP_WBUF_FREE && state != NDSP_WBUF_DONE) break;
#ifdef __3DS__
        /* The first audio chunk always goes straight to NDSP. If more
         * chunks are due, try to overlap the LCD pass with their mixes.
         * No polling loop, wait or extra work after the final chunk. */
        if (retry_views && filled && filled<=2) {
            u64 start=CTR_START();
            try_view();
            CTR_END(METRIC_RETRY,start);
            if (ctr_collect && lcd_queued) ++ctr_retry_frames;
        }
#endif
        voice_mixing(next);
        mix(wave->data_pcm16, CHUNK);
        DSP_FlushDataCache(wave->data_pcm16, CHUNK * 2 * sizeof(*pcm));
        ndspChnWaveBufAdd(0, wave);
        voice_queued();
        next = (next + 1) % COUNT;
    }
    stalled = filled ? 0 : stalled + 1;
#ifdef CTR_BENCHMARK
    /* A complete refill after priming indicates a likely queue drain,
     * not a sample-accurate count of audible underruns. */
    if (bench_started && filled==COUNT) ++bench_drains;
    bench_audio=bench_started=true;
#endif
    if (stalled > 60) {
        audio_close();
        return 0; /* Let Eidos clock the silent driver instead. */
    }
    return 1;
}
