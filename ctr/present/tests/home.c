/* From ctr/present:
 * gcc -std=c11 -Wall -Wextra -O1 -no-pie -fsanitize=address,undefined tests/home.c -o /tmp/ctr-home
 * /tmp/ctr-home
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int Result;
#define R_FAILED(r) ((r)<0)
typedef enum { APTHOOK_ONSUSPEND, APTHOOK_ONRESTORE, APTHOOK_ONSLEEP,
               APTHOOK_ONWAKEUP, APTHOOK_ONEXIT } APT_HookType;
typedef enum { GSP_RGBA8_OES, GSP_BGR8_OES } GSPGPU_FramebufferFormat;
enum { GFX_TOP, GFX_BOTTOM, GSP_SCREEN_TOP=GFX_TOP, GSP_SCREEN_BOTTOM=GFX_BOTTOM };
enum { GFX_LEFT, GFX_RIGHT };
enum { TOP=400*240, BOTTOM=320*240 };

/* libctru retains both allocations when changing to a smaller format.
 * gfxGetFramebuffer returns the back buffer and each swap toggles the
 * buffer ID immediately, before GSP has latched the new front. */
static u32 top[2][2*TOP], bottom[2][BOTTOM];
static u32 *lower_valid[2];
static struct { u32 *address; } ctr_band_buffers[2];
static GSPGPU_FramebufferFormat format[2];
static unsigned front[2], pending[2], swaps[2], sleeps, actions, flushed, invalidated;
static unsigned latch_delay[2]={2,5};
enum { OK, INVALIDATE, TOP_FLUSH, BOTTOM_FLUSH };
static unsigned fail;
static bool stereo, has_right=true;

static bool gspHasGpuRight(void) { return has_right; }
static bool gspIsPresentPending(unsigned screen)
{
    assert(screen<2);
    return pending[screen]!=0;
}
static void svcSleepThread(int64_t ns)
{
    assert(ns==1000000 && sleeps<100);
    ++sleeps;
    for (unsigned i=0;i<2;++i) if (pending[i]) --pending[i];
}
static GSPGPU_FramebufferFormat gfxGetScreenFormat(unsigned screen)
{
    assert(screen<2);
    return format[screen];
}
static void gfxSetScreenFormat(unsigned screen,GSPGPU_FramebufferFormat fmt)
{
    /* Changing the format in the retained allocations only updates
     * libctru's local state. GSP is contacted at the swap. */
    assert(screen<2);
    ++actions;
    format[screen]=fmt;
}
static void gfxSet3D(bool enabled)
{
    ++actions;
    stereo=enabled;
}
static u8 *gfxGetFramebuffer(unsigned screen,unsigned side,u16 *width,u16 *height)
{
    assert(has_right && screen<2 && !pending[screen]);
    assert(!width && !height);
    assert(side==GFX_LEFT || (side==GFX_RIGHT && screen==GFX_TOP && stereo));
    unsigned back=front[screen]^1;
    return (u8 *)(screen==GFX_TOP ? top[back]+side*TOP : bottom[back]);
}
static Result GSPGPU_InvalidateDataCache(const void *data,u32 size)
{
    assert(has_right);
    if (data==top[front[0]]) assert(size==TOP*4 && invalidated==0);
    else assert(data==bottom[front[1]] && size==BOTTOM*4 && invalidated==1);
    ++invalidated;
    ++actions;
    return fail==INVALIDATE ? -1 : 0;
}
static Result GSPGPU_FlushDataCache(const void *data,u32 size)
{
    assert(has_right);
    ++actions;
    if (data==top[front[0]^1]) {
        assert(size==TOP*3);
        if (fail==TOP_FLUSH) return -1;
        flushed|=1;
    } else {
        assert(data==bottom[front[1]^1] && size==BOTTOM*3);
        if (fail==BOTTOM_FLUSH) return -1;
        flushed|=2;
    }
    return 0;
}
static void gfxScreenSwapBuffers(unsigned screen,bool right_eye)
{
    assert(has_right && screen<2 && !pending[screen]);
    assert(right_eye==(screen==GFX_TOP && stereo));
    if (format[screen]==GSP_BGR8_OES) assert(flushed&(1u<<screen));
    ++actions;
    ++swaps[screen];
    front[screen]^=1;
    pending[screen]=latch_delay[screen];
}

#include "../home.inc"

static u32 pattern(unsigned i,unsigned seed)
{
    /* Vary all four bytes independently so channel order and lost pixels
     * are distinguishable, even at the last pixel of the right eye. */
    return (i*0x71b45213u)^seed;
}
static void verify(const u32 *original,const u8 *bgr,unsigned count,unsigned seed)
{
    for (unsigned i=0;i<count;++i) {
        u32 color=pattern(i,seed);
        assert(original[i]==color);
        if (bgr) {
            assert(bgr[3*i]==(u8)(color>>8));
            assert(bgr[3*i+1]==(u8)(color>>16));
            assert(bgr[3*i+2]==(u8)(color>>24));
        }
    }
}
static void post(unsigned id,bool s3d)
{
    stereo=s3d;
    front[0]=front[1]=id;
    format[0]=format[1]=GSP_RGBA8_OES;
    pending[0]=2;
    pending[1]=5;
    memset(top[id^1],0xcc,sizeof top[0]);
    memset(bottom[id^1],0xcc,sizeof bottom[0]);
    for (unsigned i=0;i<TOP;++i) {
        top[id][i]=pattern(i,1);
        top[id][TOP+i]=pattern(i,0xf010b82f);
    }
    for (unsigned i=0;i<BOTTOM;++i) bottom[id][i]=pattern(i,0x59fa8722);
    for (unsigned i=0;i<2;++i)
        lower_valid[i]=ctr_band_buffers[i].address=bottom[i];
    actions=sleeps=flushed=invalidated=swaps[0]=swaps[1]=0;
    home_note(top[id],bottom[id],s3d);
    assert(!actions && !sleeps);
}

static void roundtrip(unsigned id,bool s3d)
{
    /* Only reset mock instrumentation. The previous restore has posted
     * swaps, but neither LCD has latched them and no new frame exists. */
    assert(pending[0] && pending[1]);
    actions=sleeps=flushed=invalidated=swaps[0]=swaps[1]=0;
    home_hook(APTHOOK_ONSLEEP,NULL);
    home_hook(APTHOOK_ONWAKEUP,NULL);
    assert(!actions && !sleeps);
    home_hook(APTHOOK_ONSUSPEND,NULL);
    assert(!stereo && flushed==3 && invalidated==2);
    assert(!pending[0] && !pending[1]);
    unsigned before=actions;
    home_hook(APTHOOK_ONSLEEP,NULL);
    home_hook(APTHOOK_ONWAKEUP,NULL);
    home_hook(APTHOOK_ONSUSPEND,NULL);
    assert(before==actions);
    for (unsigned i=0;i<2;++i)
        assert(format[i]==GSP_BGR8_OES && front[i]==(id^1) && swaps[i]==1);
    verify(top[id],(u8 *)top[id^1],TOP,1);
    verify(top[id]+TOP,NULL,TOP,0xf010b82f);
    verify(bottom[id],(u8 *)bottom[id^1],BOTTOM,0x59fa8722);

    home_hook(APTHOOK_ONRESTORE,NULL);
    assert(stereo==s3d);
    before=actions;
    home_hook(APTHOOK_ONRESTORE,NULL);
    assert(before==actions);
    for (unsigned i=0;i<2;++i) {
        assert(format[i]==GSP_RGBA8_OES && front[i]==id && swaps[i]==2);
        assert(!lower_valid[i] && !ctr_band_buffers[i].address);
    }
    verify(top[id],NULL,TOP,1);
    verify(top[id]+TOP,NULL,TOP,0xf010b82f);
    verify(bottom[id],NULL,BOTTOM,0x59fa8722);
}

static void delayed_latch(unsigned busy)
{
    /* The game swap clears normally, but one HOME preview swap finishes
     * just after the bounded wait. Restore must wait for that LCD too. */
    post(0,true);
    latch_delay[busy]=53;
    home_hook(APTHOOK_ONSUSPEND,NULL);
    assert(!stereo && pending[busy]==3 && pending[busy^1]==0);
    latch_delay[busy]=busy==GFX_TOP ? 2 : 5;
    sleeps=0;
    home_hook(APTHOOK_ONRESTORE,NULL);
    assert(sleeps==3 && stereo && swaps[0]==2 && swaps[1]==2);
    assert(!front[0] && !front[1]);
    roundtrip(0,true);
}

static void interrupted_restore(void)
{
    post(1,true);
    home_hook(APTHOOK_ONSUSPEND,NULL);
    assert(!stereo && swaps[0]==1 && swaps[1]==1);
    has_right=false;
    home_hook(APTHOOK_ONRESTORE,NULL);
    has_right=true;
    assert(stereo && format[0]==GSP_RGBA8_OES && format[1]==GSP_RGBA8_OES);
    assert(swaps[0]==1 && swaps[1]==1);
    /* No new game frame is available on an immediate second press.
     * Never try to capture the packed preview as a full RGBA image. */
    actions=sleeps=0;
    home_hook(APTHOOK_ONSUSPEND,NULL);
    home_hook(APTHOOK_ONRESTORE,NULL);
    assert(!actions && !sleeps);
    post(1,false);
    roundtrip(1,false);
}

int main(void)
{
    /* The title may be suspended before the first game frame exists. */
    home_hook(APTHOOK_ONSUSPEND,NULL);
    home_hook(APTHOOK_ONRESTORE,NULL);
    assert(!actions && !sleeps);
    for (unsigned i=0;i<4;++i) {
        post(i&1,!(i&2));
        for (unsigned n=0;n<8;++n) roundtrip(i&1,!(i&2));
    }
    interrupted_restore();
    post(0,true);
    has_right=false;
    home_hook(APTHOOK_ONSUSPEND,NULL);
    home_hook(APTHOOK_ONRESTORE,NULL);
    has_right=true;
    assert(!actions && !sleeps);
    for (unsigned busy=0;busy<2;++busy) {
        delayed_latch(busy);
        post(1,true);
        pending[busy]=1000;
        home_hook(APTHOOK_ONSUSPEND,NULL);
        assert(sleeps==50 && !actions);
        home_hook(APTHOOK_ONRESTORE,NULL);
        assert(!actions && stereo && !swaps[0] && !swaps[1]);
    }
    /* Failed previews must never replace either live screen. A failed
     * lower flush has still overwritten the cached back buffer. */
    for (fail=INVALIDATE;fail<=BOTTOM_FLUSH;++fail) {
        post(0,true);
        home_hook(APTHOOK_ONSUSPEND,NULL);
        home_hook(APTHOOK_ONRESTORE,NULL);
        assert(stereo && !swaps[0] && !swaps[1]);
        for (unsigned i=0;i<2;++i) {
            assert(format[i]==GSP_RGBA8_OES);
            if (fail==BOTTOM_FLUSH) assert(!lower_valid[i] && !ctr_band_buffers[i].address);
        }
    }
    fail=OK;
    /* On a restore timeout, restore the local format and let the next
     * draw replace the preview. Never post a second swap over a busy LCD. */
    post(1,true);
    home_hook(APTHOOK_ONSUSPEND,NULL);
    pending[1]=1000;
    sleeps=0;
    home_hook(APTHOOK_ONRESTORE,NULL);
    assert(sleeps==50 && stereo && swaps[0]==1 && swaps[1]==1);
    assert(format[0]==GSP_RGBA8_OES && format[1]==GSP_RGBA8_OES);
    pending[1]=actions=0;
    home_hook(APTHOOK_ONSUSPEND,NULL);
    assert(!actions);
    post(0,true);
    roundtrip(0,true);
    puts("HOME rapid re-entry, RGBA8 restoration, stereo, cache invalidation and delayed handoffs passed");
}
