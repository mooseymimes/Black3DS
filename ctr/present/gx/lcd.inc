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
    C3D_FrameBuf fb, lower_fb;
    C3D_BufInfo buffers;
    PicaVertex *quads;
    C3D_Tex tiled, view;
    u32 *upload, *pending;
    bool own_color, failed, upload_failed;
    bool queued_transfer, dirty_quads, lower_pending;
    int x, y, w, h, tw, th;
    unsigned views;
} lcd;

static void lcd_transfer_height(u32 *dst,unsigned height)
{
    const u32 dim = GX_BUFFER_DIM(240,height);
    C3D_SyncDisplayTransfer(lcd.fb.colorBuf, dim, dst, dim,
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
        GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
}

static void lcd_transfer(u32 *dst) { lcd_transfer_height(dst,400); }

void gx_lcd_finish(void)
{
    if (!lcd.pending) return;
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
    if (right) {
        /* Both eye quads live in the same stable buffer. Queue the first
         * transfer before reusing the 240x400 target for the second eye.
         * Only the final transfer needs a CPU-side wait. */
        C3D_DrawArrays(GPU_TRIANGLES,0,6);
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
        lcd_transfer(dst);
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
        lcd_transfer_height(lcd.pending,pair ? 320 : 400);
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
