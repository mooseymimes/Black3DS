/* Include from entry.c after pica/render.inc. This pass shares the
 * projection shader and vertex format, never the game vertex storage. */
#include "lcd.h"
#include "layout.inc"
#include "../../system/prism.h"

/* citro3d builds that export this fence can run both the draw and the
 * last LCD transfer while the CPU works on audio and the touch screen.
 * Otherwise retain the ordinary blocking display transfer at finish. */
extern void C3Di_RenderQueueWaitDone(void) __attribute__((weak));

static struct {
    C3D_FrameBuf fb, lower_fb, second, second_lower;
    C3D_BufInfo buffers;
    PicaVertex *quads;
    C3D_Tex tiled, view;
    u32 *upload, *pending;
    bool own_color, failed, upload_failed;
    bool queued_transfer, dirty_quads, lower_pending;
    int x, y, w, h, tw, th;
    unsigned views;
} lcd;

/* Swapping both LCDs belongs at the end of the GX queue, not after a wait
 * for it. Citro3D already receives that event on the GSP thread and swaps
 * its own linked targets there. Chain onto it, so the game's next update can
 * start while the scene is still being drawn. Whoever first sees the queue
 * done takes `armed`. Everything the GPU reads must stay untouched until
 * gx_lcd_finish: the next pica_begin, compositor pass or LCD draw calls it. */
extern gxCmdQueue_s __C3D_Context __attribute__((weak)); /* its first member */
int ctr_async=1;
static struct {
    void (*next)(gxCmdQueue_s *);
    int armed, open, stereo, state;
    u64 tick;
} flip;
unsigned ctr_async_frames, ctr_async_early;
u64 ctr_async_wait;

static void flip_now(void)
{
    if (!__atomic_exchange_n(&flip.armed,0,__ATOMIC_ACQ_REL)) return;
    gfxScreenSwapBuffers(GFX_TOP,flip.stereo);
    gfxScreenSwapBuffers(GFX_BOTTOM,false);
    flip.tick=svcGetSystemTick();
}

static void flip_done(gxCmdQueue_s *queue)
{
#ifndef CTR_GUARD /* the test build swaps as late as a slow GPU could */
    flip_now();
#endif
    if (flip.next) flip.next(queue);
}

static void lcd_transfer_from(void *src,u32 *dst,unsigned height)
{
    const u32 dim = GX_BUFFER_DIM(240,height);
    C3D_SyncDisplayTransfer(src, dim, dst, dim,
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
        GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
}

static void lcd_transfer_height(u32 *dst,unsigned height)
{
    lcd_transfer_from(lcd.fb.colorBuf,dst,height);
}

static void lcd_transfer(u32 *dst) { lcd_transfer_height(dst,400); }

#ifdef CTR_GUARD
#include "../../system/soundfast/voices.h"
#include "guard.inc"
#endif

/* Hand the queued pair to the display when it is complete. */
int gx_lcd_present(int stereo)
{
    if (!ctr_async || !lcd.pending || !lcd.queued_transfer || flip.state<0) return 0;
    if (!flip.state) {
        flip.state=-1;
        if (!&__C3D_Context || !__C3D_Context.callback || access("oldwait",R_OK)==0) return 0;
        flip.next=__C3D_Context.callback;
        __C3D_Context.callback=flip_done;
        flip.state=1;
    }
    flip.stereo=stereo;
    flip.open=1;
    ++ctr_async_frames;
#ifdef CTR_GUARD
    guard_begin();
#endif
    __atomic_store_n(&flip.armed,1,__ATOMIC_RELEASE);
    /* It may have drained before there was anything to hand over. */
#ifndef CTR_GUARD
    if (gxCmdQueueWait(&__C3D_Context,0)) flip_now();
#endif
    return 1;
}

/* Finish only a pair that was handed over. A transfer queued early for the
 * coming frame stays queued. Call before choosing a back buffer: until the
 * swap has happened, the library still names the buffer being drawn. */
void gx_lcd_settle(void)
{
    if (flip.open) gx_lcd_finish();
}

/* When the last pair reached the display queue, once. */
u64 gx_lcd_flipped(void)
{
    const u64 t=flip.tick;
    flip.tick=0;
    return t;
}

void gx_lcd_finish(void)
{
    if (!lcd.pending) return;
    if (flip.open) {
        flip.open=0;
#ifdef CTR_GUARD
        guard_end();
#endif
        if (__atomic_load_n(&flip.armed,__ATOMIC_ACQUIRE)) {
            const u64 start=svcGetSystemTick();
            C3Di_RenderQueueWaitDone();
            flip_now();
            ctr_async_wait+=svcGetSystemTick()-start;
        } else {
            C3Di_RenderQueueWaitDone();
            ++ctr_async_early;
        }
        lcd.lower_pending=lcd.queued_transfer=false;
        lcd.pending=NULL;
        return;
    }
    if (lcd.queued_transfer) C3Di_RenderQueueWaitDone();
    else lcd_transfer_height(lcd.pending,lcd.lower_pending ? 320 : 400);
    lcd.lower_pending=false;
    lcd.queued_transfer = false;
    lcd.pending = NULL;
}

static void lcd_close(void)
{
    gx_lcd_finish();
    if (lcd.tiled.data) C3D_TexDelete(&lcd.tiled);
    if (lcd.upload) linearFree(lcd.upload);
    if (lcd.quads) linearFree(lcd.quads);
    if (lcd.own_color) vramFree(lcd.fb.colorBuf);
}

static bool lcd_open(void)
{
    gx_lcd_settle();
    if (lcd.failed || lcd.pending || gpu_status < 0) return false;
    if (lcd.quads) return true;
    if (!gpu_status && !pica_init()) return false;
    lcd.failed = true;
    if (atexit(lcd_close)) return false;

    /* The stereo D24S8 target is cleared before every geometry pass. Use
     * its idle depth allocation as a color-only render target. Neither
     * the original color surfaces nor the cached readback are touched. */
    void *color = NULL;
    if (target[2]) {
        C3D_FrameBuf *f = &target[2]->frameBuf;
        if (f->depthFmt == GPU_RB_DEPTH24_STENCIL8 && f->width*f->height >= 240*400)
            color = f->depthBuf;
    }
    if (!color) {
        color = vramAlloc(240*400*4);
        if (!color) return false;
        lcd.own_color = true;
    }
    C3D_FrameBufAttrib(&lcd.fb,240,400,false);
    C3D_FrameBufColor(&lcd.fb,color,GPU_RB_RGBA8);
    C3D_FrameBufDepth(&lcd.fb,NULL,GPU_RB_DEPTH24);
    lcd.lower_fb=lcd.fb;
    C3D_FrameBufAttrib(&lcd.lower_fb,240,320,false);
    /* The fallback stereo pass returns a separate, completed linear
     * readback. Its scratch colour attachment is idle for LCD rendering,
     * just like the depth attachment used above. Keep both outputs alive
     * until a single queue split, with no extra VRAM allocation. */
    if (target[2] && C3Di_RenderQueueWaitDone && access("separatelcd",R_OK)) {
        C3D_FrameBuf *f=&target[2]->frameBuf;
        if (f->colorFmt==GPU_RB_RGBA8 && f->colorBuf && f->colorBuf!=color &&
            f->width*f->height>=240*400) {
            lcd.second=lcd.fb;
            lcd.second_lower=lcd.lower_fb;
            C3D_FrameBufColor(&lcd.second,f->colorBuf,GPU_RB_RGBA8);
            C3D_FrameBufColor(&lcd.second_lower,f->colorBuf,GPU_RB_RGBA8);
        }
    }
    lcd.quads = linearAlloc(30*sizeof(PicaVertex));
    if (!lcd.quads) return false;
    BufInfo_Init(&lcd.buffers);
    if (BufInfo_Add(&lcd.buffers,lcd.quads,sizeof(PicaVertex),3,0x210) < 0)
        return false;
    lcd.failed = false;
    return true;
}

static bool lcd_open_upload(void)
{
    if (lcd.upload_failed || !lcd_open()) return false;
    if (lcd.upload) return true;
    lcd.upload_failed = true;
    /* One atlas for both software screens. If the larger allocation
     * fails, keep the original single-screen path and lower CPU blit. */
    if (CTR_PRISM_ACTIVE) {
        lcd.upload=linearAlloc(256*384*4);
        if (lcd.upload) {
            if (C3D_TexInitVRAM(&lcd.tiled,256,512,GPU_RGBA8) ||
                C3D_TexInit(&lcd.tiled,256,512,GPU_RGBA8)) {
                lcd.upload_failed=false;
                return true;
            }
            linearFree(lcd.upload);
            lcd.upload=NULL;
        }
    }
    lcd.upload = linearAlloc(256*240*4);
    if (!lcd.upload) return false;
    if (!C3D_TexInitVRAM(&lcd.tiled,256,256,GPU_RGBA8) &&
        !C3D_TexInit(&lcd.tiled,256,256,GPU_RGBA8)) {
        linearFree(lcd.upload);
        lcd.upload = NULL;
        return false;
    }
    lcd.upload_failed = false;
    return true;
}

/* The linear source bytes R,G,B,A read as A,B,G,R in a little-endian
 * GPU_RGBA8 texture. Assemble R,G,B from sampled A,B,G using three TEV
 * channel masks. Native C3D textures only need a plain replacement. */
static void lcd_channels(bool uploaded)
{
    C3D_TexEnv *env[3];
    for (int i=0; i<3; ++i) {
        env[i] = C3D_GetTexEnv(i);
        C3D_TexEnvInit(env[i]);
    }
    C3D_TexEnvSrc(env[0],C3D_Both,GPU_TEXTURE0,0,0);
    if (!uploaded) return;
    static const GPU_TEVOP_RGB op[3] = {
        GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_B, GPU_TEVOP_RGB_SRC_G
    };
    for (unsigned i=0; i<3; ++i) {
        C3D_TexEnvSrc(env[i],C3D_RGB,GPU_TEXTURE0,GPU_CONSTANT,GPU_PREVIOUS);
        C3D_TexEnvOpRgb(env[i],op[i],GPU_TEVOP_RGB_SRC_COLOR,GPU_TEVOP_RGB_SRC_COLOR);
        C3D_TexEnvFunc(env[i],C3D_RGB,i ? GPU_MULTIPLY_ADD : GPU_MODULATE);
        C3D_TexEnvColor(env[i],255u << (8*i));
    }
    C3D_TexEnvOpAlpha(env[0],GPU_TEVOP_A_SRC_R,0,0);
}

/* Only the mapping changes these vertices. The texture may have entirely
 * new pixels and still use the existing, already flushed linear buffer.
 * Zero views denotes the packed CPU layout. A failed nonblocking attempt
 * leaves dirty_quads set for the first successful submission. */
static unsigned lcd_vertices(int x,int y,int w,int h,int tw,int th,unsigned views)
{
    if (CTR_PRISM_ACTIVE && lcd.views==views && lcd.w==w && lcd.h==h &&
        lcd.x==x && lcd.y==y && lcd.tw==tw && lcd.th==th)
        return views ? 6*views : w==320 ? 30 : 6;
    lcd.x=x; lcd.y=y; lcd.w=w; lcd.h=h;
    lcd.tw=tw; lcd.th=th; lcd.views=views;
    lcd.dirty_quads=true;
    if (!views) {
        unsigned count=lcd_packed_quads(lcd.quads,w);
        if (th==512) lcd_half_height(lcd.quads,count);
        return count;
    }
    for (unsigned i=0;i<views;++i)
        lcd_quad(lcd.quads+6*i,0,0,1,1,x,y+h*(int)i,w,h,tw,th);
    return 6*views;
}

enum { LCD_WAIT, LCD_TRY, LCD_APPEND };
static int lcd_draw(C3D_Tex *tex, unsigned rows, unsigned count, int wide, void *dst, void *right,
                    unsigned mode)
{
    /* A direct view may still be rendering. On a busy early attempt leave
     * the queue, framebuffer and pending transfer untouched for retry. */
    if (mode==LCD_APPEND) C3D_FrameSplit(GX_CMDLIST_FLUSH);
    else if (!C3D_FrameBegin(mode==LCD_TRY ? C3D_FRAME_NONBLOCK : 0)) return 0;
    if (lcd.dirty_quads) {
        GSPGPU_FlushDataCache(lcd.quads,count*sizeof(PicaVertex));
        lcd.dirty_quads=false;
    }
    /* Inside a frame the transfer goes into the same ordered GX command
     * queue as the draw. There is no CPU wait for the intermediate image. */
    if (rows) {
        const u32 dim = GX_BUFFER_DIM(256,rows);
        C3D_SyncDisplayTransfer(lcd.upload,dim,tex->data,dim,
            GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
            GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
    }
    if (!wide) C3D_FrameBufClear(&lcd.fb,C3D_CLEAR_COLOR,0,0);

    C3D_BufInfo orig = *C3D_GetBufInfo();
    C3D_TexEnv saved_env[3];
    for (int i=0; i<3; ++i) saved_env[i] = *C3D_GetTexEnv(i);
    C3D_SetBufInfo(&lcd.buffers);
    C3D_SetFrameBuf(&lcd.fb);
    C3D_SetViewport(0,wide ? 0 : 40,240,wide ? 400 : 320);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,240,400);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,eye_uniform,1,0,0,0);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false,GPU_ALWAYS,GPU_WRITE_COLOR);
    C3D_AlphaTest(false,GPU_ALWAYS,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,GPU_ZERO,GPU_ONE,GPU_ZERO);
    lcd_channels(rows != 0);
    lcd.view = *tex;
    lcd.view.lodParam = 0;
    C3D_TexSetFilter(&lcd.view,GPU_NEAREST,GPU_NEAREST);
    C3D_TexSetWrap(&lcd.view,GPU_CLAMP_TO_EDGE,GPU_CLAMP_TO_EDGE);
    C3D_TexBind(0,&lcd.view);
    const bool pair=rows==384;
    const bool paired=right && wide && !pair && CTR_PRISM_ACTIVE && lcd.second.colorBuf;
    if (right) {
        C3D_DrawArrays(GPU_TRIANGLES,0,6);
        if (paired) C3D_SetFrameBuf(&lcd.second);
        else {
            C3D_FrameSplit(GX_CMDLIST_FLUSH);
            lcd_transfer(dst);
        }
        if (pair) {
            /* The upper transfer has consumed the shared render target.
             * Rotate and scale the touch screen into exactly 240x320. */
            C3D_SetFrameBuf(&lcd.lower_fb);
            C3D_SetViewport(0,0,240,320);
            C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,240,320);
        }
        C3D_DrawArrays(GPU_TRIANGLES,6,6);
    } else {
        C3D_DrawArrays(GPU_TRIANGLES,0,count);
    }
    lcd.pending = right ? right : dst;
    lcd.lower_pending=pair;
    lcd.queued_transfer = CTR_PRISM_ACTIVE && C3Di_RenderQueueWaitDone;
    if (lcd.queued_transfer) {
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
        if (paired) {
            lcd_transfer(dst);
            lcd_transfer_from(lcd.second.colorBuf,lcd.pending,400);
        } else lcd_transfer_height(lcd.pending,pair ? 320 : 400);
    }
    C3D_FrameEnd(GX_CMDLIST_FLUSH);

    /* Restore the state normally set only during pica_init. pica_draw
     * selects its own render target, alpha test, viewport and eye. Each
     * draw_eye resets the scissor, culling, depth mode and texture. */
    C3D_SetBufInfo(&orig);
    for (int i=0; i<3; ++i) C3D_SetTexEnv(i,&saved_env[i]);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    return 1;
}

#ifdef __arm__
#include "menu.inc"
#include "title.inc"
#endif

int gx_lcd_submit_texture(C3D_Tex *tex, int x, int y, int w, int h, int wide, void *dst)
{
    if (!dst || !tex || !tex->data || C3D_TexGetType(tex) != GPU_TEX_2D ||
        !w || !h || x < 0 || y < 0 || x > tex->width || y > tex->height ||
        w < -x || w > tex->width-x || h < -y || h > tex->height-y ||
        !lcd_open() || tex->data == lcd.fb.colorBuf) return 0;
    unsigned n=lcd_vertices(x,y,w,h,tex->width,tex->height,1);
    return lcd_draw(tex,0,n,wide,dst,NULL,LCD_WAIT);
}

/* The direct wide renderer stacks both eyes at the top of a 512x512 texture. */
static int lcd_direct_view(C3D_Tex *tex, unsigned width, unsigned height, void *left, void *right,
                           unsigned mode)
{
    if (!left || left==right || !tex || !tex->data ||
        !((width==320 && height==192) || (width==400 && height==240)) ||
        C3D_TexGetType(tex)!=GPU_TEX_2D || tex->width!=512 || tex->height!=512 ||
        !lcd_open() || tex->data==lcd.fb.colorBuf) return 0;
    const unsigned views=right ? 2 : 1;
    unsigned n=lcd_vertices(0,0,width,height,512,512,views);
    return lcd_draw(tex,0,n,1,left,right,mode);
}

int gx_lcd_submit_pair(C3D_Tex *tex, unsigned width, unsigned height, void *left, void *right)
{
    return right && lcd_direct_view(tex,width,height,left,right,LCD_WAIT);
}

int gx_lcd_try_view(C3D_Tex *tex, unsigned width, unsigned height, void *left, void *right)
{
    return lcd_direct_view(tex,width,height,left,right,LCD_TRY);
}

int gx_lcd_texture(C3D_Tex *tex, int x, int y, int w, int h, int wide, void *dst)
{
    if (!gx_lcd_submit_texture(tex,x,y,w,h,wide,dst)) return 0;
    gx_lcd_finish();
    return 1;
}

static int lcd_cpu_eye(const u8 *src, unsigned width, void *dst)
{
    unsigned rows = lcd_pack((u8 *)lcd.upload,src,width);
    GSPGPU_FlushDataCache(lcd.upload,256*rows*4);
    unsigned n = lcd_vertices(0,0,width,192,256,lcd.tiled.height,0);
    return lcd_draw(&lcd.tiled,rows,n,width == 320,dst,NULL,LCD_WAIT);
}

int gx_lcd_menu(const u8 *top,const u8 *bottom,void *upper,void *lower)
{
    if (!top || !bottom || !upper || !lower || upper==lower || fx.previous_image ||
        !lcd_open_upload() || lcd.tiled.height!=512) return 0;
    lcd_pack((u8 *)lcd.upload,top,256);
    lcd_pack((u8 *)(lcd.upload+256*192),bottom,256);
    GSPGPU_FlushDataCache(lcd.upload,256*384*4);
    unsigned n=lcd_vertices(0,0,256,192,256,512,2);
    return lcd_draw(&lcd.tiled,384,n,0,upper,lower,LCD_WAIT);
}

int gx_lcd_submit(const u8 *src, const u8 *right, unsigned width,
                  void *dst_l, void *dst_r)
{
    if (fx.previous_image && !right && width==256 &&
        gx_lcd_submit_texture(fx.previous_image,0,0,256,192,0,dst_l))
        return 1;
    if (!src || !dst_l || (width != 256 && width != 320) ||
        (right && (!dst_r || dst_l == dst_r)) || !lcd_open_upload()) return 0;
    if (!lcd_cpu_eye(src,width,dst_l)) return 0;
    if (!right) return 1;
    gx_lcd_finish();
    return lcd_cpu_eye(right,width,dst_r);
}

int gx_lcd_top(const u8 *src, const u8 *right, unsigned width,
               void *dst_l, void *dst_r)
{
    if (!gx_lcd_submit(src,right,width,dst_l,dst_r)) return 0;
    gx_lcd_finish();
    return 1;
}
