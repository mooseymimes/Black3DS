/* Small test double for libctru. Only used by test.c on a host compiler. */
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int16_t s16;
typedef int Result;
typedef struct { unsigned px, py; } touchPosition;
typedef struct { s16 *data_pcm16; u32 nsamples; u8 status; } ndspWaveBuf;

enum {
    GSP_SCREEN_TOP, GSP_SCREEN_BOTTOM, GFX_TOP = 0, GFX_BOTTOM = 1,
    GFX_LEFT = 0, GFX_RIGHT = 1,
    KEY_SELECT = 4, KEY_START = 8, KEY_R = 256, KEY_L = 512,
    KEY_X = 1024, KEY_Y = 2048, KEY_B = 2, KEY_TOUCH = 1 << 20, SYSCLOCK_ARM11 = 268111856,
    NDSP_OUTPUT_STEREO = 1, NDSP_FORMAT_STEREO_PCM16 = 6, NDSP_INTERP_LINEAR = 1,
    NDSP_WBUF_FREE = 0, NDSP_WBUF_QUEUED = 1, NDSP_WBUF_DONE = 3
};

static u64 now;
static unsigned battle_overlays;
static int bw_overlay_is_loaded(unsigned id)
{
    /* No menu is open in these tests. */
    if (id==67 || id==70 || id==91 || id==110 || id==111 || id==131 || id==174 || id==211) return 0;
    assert(id >= 93 && id <= 95);
    return (battle_overlays >> (id-93)) & 1;
}
static u32 keys, frame_left[400*240], frame_right[400*240], frame_bottom[2][320*240];
static touchPosition position;
static float slider;
static bool running = true, stereo;
static unsigned pending;
static int ndsp_result, ndsp_closed;
static unsigned queue_count, flushes, bottom_side, left_flushes, right_flushes;
static bool aptMainLoop(void) { return running; }
static u64 svcGetSystemTick(void) { return now; }
static void svcSleepThread(u64 ns) { now += (ns*SYSCLOCK_ARM11 + 999999999ull)/1000000000ull; }
static void hidScanInput(void) {}
static u32 hidKeysHeld(void) { return keys; }
static void hidTouchRead(touchPosition *out) { *out = position; }
static float osGet3DSliderState(void) { return slider; }
static bool gspIsPresentPending(unsigned screen) { return !!(pending & (1u<<screen)); }
#ifdef __3DS__
typedef enum { GSPGPU_EVENT_VBlank0, GSPGPU_EVENT_VBlank1 } GSPGPU_Event;
static unsigned waits[2];
static bool in_flight;
static void gspWaitForEvent(GSPGPU_Event event, bool next)
{
    assert(!next && gspIsPresentPending(event));
    ++waits[event];
    pending &= ~(1u<<event);
}
#else
static void gspWaitForVBlank(void) { pending = 0; }
#endif
static void gfxSet3D(bool active) { assert(!gspIsPresentPending(GSP_SCREEN_TOP)); stereo = active; }
static u8 *gfxGetFramebuffer(int screen, int side, void *w, void *h)
{
    assert(!gspIsPresentPending(screen) && !w && !h && !(side && (!stereo || screen)));
    return (u8 *)(screen ? frame_bottom[bottom_side] : side ? frame_right : frame_left);
}
static void gfxFlushBuffers(void) { flushes++; }
static Result GSPGPU_FlushDataCache(const void *dst, u32 bytes)
{
    if (dst == frame_bottom[bottom_side]) {
        assert(!gspIsPresentPending(GSP_SCREEN_BOTTOM) && bytes == sizeof(frame_bottom[0]));
        return 0;
    }
    assert(!pending && bytes == sizeof(frame_left));
    if (dst == frame_left) left_flushes++;
    else {
        assert(stereo && dst == frame_right);
        right_flushes++;
    }
    return 0;
}
static void gfxScreenSwapBuffers(int screen, bool s3d)
{
    assert(!gspIsPresentPending(screen) && s3d == (!screen && stereo));
#ifdef __3DS__
    assert(!in_flight);
#endif
    if (screen == GFX_BOTTOM) bottom_side ^= 1;
    pending |= 1u<<screen;
}

#define R_FAILED(r) ((r) < 0)
#define linearAlloc malloc
#define linearFree free
static int ndspInit(void) { return ndsp_result; }
static void ndspExit(void) { ndsp_closed++; }
static void ndspChnWaveBufClear(int id) { assert(!id); }
static void ndspSetOutputMode(int mode) { assert(mode == 1); }
static void ndspChnReset(int id) { assert(!id); }
static void ndspChnSetRate(int id, float rate) { assert(!id && rate == 32768); }
static void ndspChnSetInterp(int id, int interp) { assert(!id && interp == 1); }
static void ndspChnSetFormat(int id, int fmt) { assert(!id && fmt == 6); }
static void ndspChnSetMix(int id, float *mix) { assert(!id && mix[0] == 1 && mix[1] == 1); }
static void DSP_FlushDataCache(void *p, unsigned size) { assert(p && size == 1024); }
static void ndspChnWaveBufAdd(int id, ndspWaveBuf *buf)
{
    assert(!id && buf->nsamples == 256 && buf->status != NDSP_WBUF_QUEUED);
    assert(buf->data_pcm16[0] == (short)queue_count);
    buf->status = NDSP_WBUF_QUEUED;
    queue_count++;
}
