/* Direct 320x192 or 400x240 views on the same 512Â² GPU texture. No transfer to the
 * game's frame buffers unless diagnostics request one or an LCD draw fails. */
extern int ctr_wants_pixels(void);
extern unsigned ctr_native_res;
extern void ctr_native_capture(int right,const unsigned char *pixels);
static struct {
    PicaSurface image;
    int initialized, views;
    unsigned width, height;
    u8 *pixels[2], *top;
    void *queued_left, *queued_right;
} field;

static unsigned prism_lcd_count;
unsigned ctr_prism_lcd_count(void)
{
    unsigned n=prism_lcd_count;
    prism_lcd_count=0;
    return n;
}

static struct {
    TileCache extra;
    PicaSurface sprites, back;
    u8 objects[256*192], palette[512];
    u8 mask[256*192/8];
    u16 colors[256];
    int valid, mixed;
    C3D_Tex *planes[3], *obj, *rear;
} combat;

#include "../present/gx/objects.inc"
#include "backdrop.inc"

static void field_close(void)
{
    gx_lcd_finish();
    release_surface(&combat.extra.layer);
    release_surface(&combat.sprites);
    release_surface(&combat.back);
    release_surface(&field.image);
    art_release();
}

/* Convert each changed OBJ plane once. Paletted DS sprites already have
 * a resolved mask and priority, independent of both camera views. */
static int battle_upload(const PicaBattle *b)
{
    if (b->art && !art_upload(b->art)) return 0;
    for (unsigned i=0;i<3;++i) {
        combat.planes[i]=NULL;
        if (!(b->enabled&(1u<<i))) continue;
        combat.planes[i]=tile_texture(i<2 ? &fx.bg[i] : &combat.extra,&b->bg[i]);
        if (!combat.planes[i]) return 0;
    }
    combat.obj=combat.rear=NULL;
    if (!b->obj && !b->quads) return 1;
    if (!combat.sprites.valid && !make_surface(&combat.sprites,0,0)) return 0;
    if (b->quads) {
        combat.valid=0;
        sprint_upload(b->quads,b->palette);
        return 1;
    }
    sprint.valid=0;
    combat.obj=&combat.sprites.tex;
    if (b->behind) {
        if (!combat.back.valid && !make_surface(&combat.back,0,0)) return 0;
        combat.rear=&combat.back.tex;
    }
    /* The filtered path composites OBJs before scaling. A change to a
     * moving cursor or the priority mask only invalidates its 8-line
     * Morton bands. The direct-quad path shares the sprite allocation
     * and clears combat.valid, forcing a full refresh on a mode change. */
    const int full=!combat.valid || combat.mixed!=!!b->behind ||
                   memcmp(combat.palette,b->palette,sizeof combat.palette);
    if (full) {
        if (b->behind) memcpy(combat.mask,b->behind,sizeof combat.mask);
        for (unsigned i=1;i<256;++i)
            combat.colors[i]=pica_5551(b->palette[2*i]|b->palette[2*i+1]<<8);
        memcpy(combat.palette,b->palette,sizeof combat.palette);
    }
    u16 *dst=combat.obj->data,*rear=combat.rear ? combat.rear->data : NULL;
    unsigned first=24,end=0;
    for (unsigned row=0;row<24;++row) {
        const unsigned start=row*2048;
        const u8 *src=b->obj+start;
        u8 *old=combat.objects+start;
        int dirty=full;
        if (!full && b->behind && memcmp(combat.mask+row*256,b->behind+row*256,256)) {
            memcpy(combat.mask+row*256,b->behind+row*256,256);
            dirty=1;
        }
        if (!dirty && !memcmp(old,src,2048)) continue;
        memcpy(old,src,2048);
        if (!end) first=row;
        end=row+1;
        for (unsigned y=row*8;y<(row+1)*8;++y) for (unsigned x=0;x<256;++x) {
            const unsigned i=y*256+x, at=tile_offset(x,y);
            const u16 rgba=combat.colors[b->obj[i]];
            if (rear) {
                const int back=b->behind[i>>3]&(1u<<(i&7));
                dst[at]=back ? 0 : rgba;
                rear[at]=back ? rgba : 0;
            } else dst[at]=rgba;
        }
    }
    if (end) {
        flush_overlay(dst,first,end);
        if (rear) flush_overlay(rear,first,end);
    }
    combat.mixed=!!b->behind;
    combat.valid=1;
    return 1;
}

/* A 4:5 stretch with point sampling doubles every fourth stroke. The
 * transparent texels in both UI formats are black, so interpolation
 * already weights the color by coverage. Keep the original sampler
 * for subsequent feedback and 1:1 draws using the same cache. */
static void overlay_blend(void)
{
    GPU_BLENDFACTOR dst=field.width==400 ? GPU_ONE_MINUS_SRC_ALPHA : GPU_ZERO;
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,dst,GPU_ONE,dst);
}

static void overlay_rect(C3D_Tex *tex)
{
    if (field.width!=400) { feedback_rect(tex); return; }
    C3D_TexSetFilter(tex,GPU_LINEAR,GPU_LINEAR);
    feedback_rect(tex);
    C3D_TexSetFilter(tex,GPU_NEAREST,GPU_NEAREST);
}

/* With coverage c, preserve the DS weights on covered pixels and the
 * world on uncovered pixels: EVA*sample.rgb + (1-c*(1-EVB))*dst.
 * EVB=1 is additive. Keep c for the alpha test in that case. */
static void blend_plane(C3D_Tex *tex,unsigned alpha)
{
    unsigned a=alpha&31, d=(alpha>>8)&31;
    a=a>=16 ? 255 : a*16;
    d=d>=16 ? 255 : d*16;
    C3D_BlendingColor(a*0x010101u|(d<<24));
    GPU_BLENDFACTOR src=a==255 ? GPU_ONE : GPU_CONSTANT_COLOR;
    if (field.width!=400) {
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,src,
                       d ? GPU_CONSTANT_ALPHA : GPU_ZERO,GPU_ONE,GPU_ZERO);
        feedback_rect(tex);
        return;
    }
    if (!a && d==255) return;
    int modulate=d && d!=255;
    C3D_TexEnv saved;
    if (modulate) {
        C3D_TexEnv *env=C3D_GetTexEnv(0);
        saved=*env;
        C3D_TexEnvSrc(env,C3D_Alpha,GPU_TEXTURE0,GPU_CONSTANT,0);
        C3D_TexEnvFunc(env,C3D_Alpha,GPU_MODULATE);
        C3D_TexEnvColor(env,(255u-d)<<24);
    }
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,src,
                   d==255 ? GPU_ONE : GPU_ONE_MINUS_SRC_ALPHA,GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    overlay_rect(tex);
    if (modulate) C3D_SetTexEnv(0,&saved);
}

static void battle_layers(const PicaBattle *b)
{
    overlay_blend();
    if (b->quads) sprint_draw(1);
    if (combat.obj && b->priority==1) overlay_rect(combat.obj);
    if (combat.rear) overlay_rect(combat.rear);
    if (combat.planes[2]) overlay_rect(combat.planes[2]);
    if (combat.planes[1]) overlay_rect(combat.planes[1]);
    if (combat.planes[0]) {
        blend_plane(combat.planes[0],b->alpha);
        overlay_blend();
    }
    if (combat.obj && !b->priority) overlay_rect(combat.obj);
    if (b->quads) sprint_draw(0);
}

static int field_init(void)
{
    if (field.initialized) return field.initialized>0;
    field.initialized=-1;
    if (!access("cpulcd",R_OK) || !access("cpufield",R_OK) ||
        !feedback_init() || !lcd_open()) return 0;
    PicaSurface *s=&field.image;
    if (!C3D_TexInitVRAM(&s->tex,512,512,GPU_RGBA8)) return 0;
    s->valid=1;
    C3D_TexSetFilter(&s->tex,GPU_NEAREST,GPU_NEAREST);
    C3D_TexSetWrap(&s->tex,GPU_CLAMP_TO_EDGE,GPU_CLAMP_TO_EDGE);
    s->rt=C3D_RenderTargetCreateFromTex(&s->tex,GPU_TEXFACE_2D,0,GPU_RB_DEPTH24_STENCIL8);
    if (!s->rt || atexit(field_close)) { field_close(); return 0; }
    field.initialized=1;
    fprintf(stderr,"PICA direct wide target ready\n");
    return 1;
}

/* Keep the DS UI centered at 80% of the eye width. Only the screen-space
 * overlays use the 4:5 filter, after drawing full-size geometry. */
static void field_layers(unsigned y,unsigned bg,C3D_Tex *hud,C3D_Tex *rear,unsigned alpha,int shade,
                         const PicaBattle *battle)
{
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,0,0);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false,GPU_ALWAYS,GPU_WRITE_COLOR);
    C3D_AlphaTest(true,GPU_GREATER,0);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,eye_uniform,1,0,0,0);
    C3D_TexEnv *env=C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env,C3D_Both,GPU_CONSTANT,0,0);
    C3D_TexEnvFunc(env,C3D_Both,GPU_REPLACE);
    C3D_SetViewport(0,y,field.width,field.height);
    if (shade) {
        /* Apply BLDY only to the 3D world, including the side margins.
         * Preserve coverage for the backdrop pass and draw the UI later. */
        unsigned amount=shade<0 ? -shade : shade;
        C3D_TexEnvColor(env,shade<0 ? 0xff000000u : 0xffffffffu);
        C3D_BlendingColor(((amount*255+8)/16)<<24);
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_CONSTANT_ALPHA,
                       GPU_ONE_MINUS_CONSTANT_ALPHA,GPU_ZERO,GPU_ONE);
        C3D_DrawArrays(GPU_TRIANGLES,0,6);
        env=C3D_GetTexEnv(0);
    }
    if (battle && battle->art) {
        art_draw();
        env=C3D_GetTexEnv(0);
    }
    C3D_TexEnvColor(env,bg);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE_MINUS_DST_ALPHA,
                   GPU_DST_ALPHA,GPU_ONE,GPU_ZERO);
    C3D_DrawArrays(GPU_TRIANGLES,0,6);

    C3D_SetViewport(field.width/10,y,field.width*4/5,field.height);
    env=C3D_GetTexEnv(0);
    C3D_TexEnvSrc(env,C3D_Both,GPU_TEXTURE0,0,0);
    if (battle && !hud) { battle_layers(battle); return; }
    if (rear) blend_plane(rear,alpha);
    if (hud) {
        overlay_blend();
        if (battle && combat.planes[2]) overlay_rect(combat.planes[2]);
        if (battle && combat.obj && battle->priority) overlay_rect(combat.obj);
        overlay_rect(hud);
        if (battle && combat.obj && !battle->priority) overlay_rect(combat.obj);
    }
}

/* MASTER_BRIGHT is last, after all the UI and any BG0-only shading.
 * The eyes occupy adjacent rows. One quad covers both, including the
 * wide margins, with no GPU readback or intermediate 320-wide image. */
static void master_fade(unsigned master,unsigned views)
{
    unsigned height=field.height*views;
    C3D_SetViewport(0,512-height,field.width,height);
    C3D_TexEnv *env=C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env,C3D_Both,GPU_CONSTANT,0,0);
    C3D_TexEnvColor(env,(master>>14)==1 ? 0xffffffffu : 0xff000000u);
    C3D_BlendingColor((((master&31u)*255u+8u)/16u)<<24);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_CONSTANT_ALPHA,
                   GPU_ONE_MINUS_CONSTANT_ALPHA,GPU_ZERO,GPU_ONE);
    C3D_DrawArrays(GPU_TRIANGLES,0,6);
}

/* End the direct scene and, where possible, submit its LCD pass in the
 * same ordered queue. The scene split flushes color/depth before the
 * field texture is sampled. Reserve command space for both eyes. No
 * backbuffer changes hands until the lower screen has also succeeded. */
static void field_end(unsigned views)
{
    field.views=views;
#ifndef CTR_PRISM_SEPARATE_LCD
    extern int ctr_prism_buffers(unsigned,void **,void **) __attribute__((weak));
    void *l,*r;
    if (CTR_PRISM_ACTIVE && C3Di_RenderQueueWaitDone && ctr_prism_buffers &&
        gpuCmdBufSize>=gpuCmdBufOffset && gpuCmdBufSize-gpuCmdBufOffset>=4096 &&
        ctr_prism_buffers(views,&l,&r) &&
        lcd_direct_view(&field.image.tex,field.width,field.height,l,r,LCD_APPEND)) {
        field.queued_left=l;
        field.queued_right=r;
        return;
    }
#endif
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
}

/* The viewport is bottom-origin. Storage and the LCD transfer both
 * start at row zero, with the right eye immediately after the left.
 * Clear only whole tile rows, plus one guard tile for edge filtering.
 * Leave the draw target and its texture coordinates at the full size. */
static void field_clear(C3D_RenderTarget *rt,unsigned views,u32 color)
{
    C3D_FrameBuf active=rt->frameBuf;
    const unsigned rows=views*field.height+8;
    if (!active.block32 && !(rows&7) && rows<active.height) {
        if (ctr_collect) field_clear_saved+=(active.height-rows)*active.width*8/1024;
        active.height=rows;
    }
    C3D_FrameBufClear(&active,C3D_CLEAR_ALL,color,0);
}

int pica_direct(unsigned used,unsigned views,unsigned backdrop,
                const PicaTileLayer *hud,const PicaTileLayer *text,unsigned alpha,int shade,
                const PicaBattle *battle,unsigned master)
{
    if (scene.width!=320 || (views!=1 && views!=2) ||
        scene.height!=192*views || !field_init()) return 0;
    C3D_Tex *front=NULL,*rear=NULL;
    const int opaque=(master&31)==16;
    /* Resolve CPU-side draw state while the previous queue can still
     * be busy. A solid fade needs neither HUD data nor material uploads.
     * Texture, map and sprite caches validate their live sources on the
     * next visible draw, including changes during the fade. */
    if (!opaque) {
        if (hud) front=tile_texture(&fx.bg[0],hud);
        if (text) rear=tile_texture(&fx.bg[1],text);
        if ((hud && !front) || (text && !rear) || (battle && !battle_upload(battle))) return 0;
        battle_prepare_draw();
        pica_prepare_textures();
    }
    if (!C3D_FrameBegin(0)) return 0;
    /* Effects last a few seconds. Give the memory back well after the
     * last frame that could sample it. */
    if (art.valid && !(battle && battle->art) && ++art.idle>600) art_release();
    C3D_RenderTarget *rt=field.image.rt;
    /* Latch dimensions with this frame so a menu change cannot alter a
     * queued LCD copy. Two full 240-line eyes fit without reallocating. */
    field.width=ctr_native_res ? 400 : 320;
    field.height=ctr_native_res ? 240 : 192;
    if (ctr_collect && field.width==400) ++ctr_native_frames;
    if (master && ctr_collect) ++ctr_gpu_fades;
    if (opaque) {
        field_clear(rt,views,(master>>14)==1 ? 0xffffffffu : 0xffu);
        C3D_FrameDrawOn(rt);
        field_end(views);
        return views;
    }
    field_clear(rt,views,scene.clear);
    C3D_FrameDrawOn(rt);
    C3D_AlphaTest(true,GPU_GREATER,scene.alpha);
    flush_geometry(used);
    for (unsigned k=0;k<views;++k)
        draw_view(512-(k+1)*field.height,k,field.width,field.height);
    C3D_BufInfo old=*C3D_GetBufInfo();
    C3D_BufInfo *b=C3D_GetBufInfo();
    BufInfo_Init(b);
    BufInfo_Add(b,fx.quad,sizeof(*fx.quad),3,0x210);
    for (unsigned k=0;k<views;++k)
        field_layers(512-(k+1)*field.height,backdrop,front,rear,alpha,shade,battle);
    if (master) master_fade(master,views);
    C3D_SetBufInfo(&old);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    field_end(views);
    if (battle && battle->quads) ++sprint.planes;
    return views;
}

static void field_copy(int views,int previous)
{
    can_reuse=0;
    for (int k=0;k<views;++k) {
        _Static_assert(512*240<=320*384, "native readback must fit stereo scratch");
        u32 *src=(u32*)field.image.tex.data+k*512*field.height;
        u32 dim=GX_BUFFER_DIM(512,field.height);
        C3D_SyncDisplayTransfer(src,dim,readback,dim,
            GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8)|GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
        GSPGPU_InvalidateDataCache(readback,512*field.height*4);
        /* Keep the legacy 320-wide debug buffers and CPU fallback in
         * bounds. The normal LCD path samples the full native image. */
        for (unsigned y=0;y<192;++y) {
            u32 *dst=(u32*)(field.pixels[k]+y*320*4);
            unsigned sy=field.width==400 ? (5*y+2)/4 : y;
            for (unsigned x=0;x<320;++x) {
                unsigned sx=field.width==400 ? (5*x+2)/4 : x;
                dst[x]=__builtin_bswap32(readback[sy*512+sx]);
            }
            if (!previous && !k) memcpy(field.top+y*256*4,dst+32,256*4);
        }
        if (!previous && field.width==400 && ctr_wants_pixels()) {
            /* Compact into the same scratch after the compatibility copy.
             * Invalidate again before the next GPU write to this buffer. */
            for (unsigned y=0;y<240;++y)
                for (unsigned x=0;x<400;++x)
                    readback[y*400+x]=__builtin_bswap32(readback[y*512+x]);
            ctr_native_capture(k,(const u8 *)readback);
            GSPGPU_FlushDataCache(readback,400*240*4);
        }
    }
}

static void field_snapshot(void) { field_copy(field.views,0); }

/* During an encounter the DS captures the map at 256x192. The last
 * direct texture still has the actual scenery outside that rectangle.
 * Copy only once and never touch the game's new top screen or capture. */
void pica_previous_view(int views)
{
    if (!field.views && field.initialized>0 && field.pixels[0] && (views==1 || views==2))
        field_copy(views,1);
}

void pica_view_buffers(u8 *left,u8 *right,u8 *top)
{
    field.pixels[0]=left;
    field.pixels[1]=right;
    field.top=top;
    if (ctr_wants_pixels()) field_snapshot();
}

/* A rejected lower LCD or changed destination must finish any earlier
 * transfer before rendering a replacement into the same backbuffer. */
static int field_take_lcd(void *l,void *r)
{
    if (!field.queued_left) return 0;
    bool match=l==field.queued_left && r==field.queued_right;
    field.queued_left=field.queued_right=NULL;
    if (!match) {
        gx_lcd_finish();
        return 0;
    }
    field.views=0;
    if (ctr_collect) ++prism_lcd_count;
    return 1;
}

void pica_cancel_direct(void)
{
    field_take_lcd(NULL,NULL);
    field.views=0;
}

/* Before audio, submit only if the GPU is already free. Keep both eyes
 * latched on a miss. pica_lcd_field will wait and handle fallback later. */
int pica_try_lcd_field(void *l,void *r)
{
    if (field_take_lcd(l,r)) return 1;
    if (!field.views || (field.views==2 && !r)) return 0;
    if (!gx_lcd_try_view(&field.image.tex,field.width,field.height,l,field.views==2 ? r : NULL))
        return 0;
    field.views=0;
    return 1;
}

int pica_lcd_field(void *l,void *r)
{
    if (field_take_lcd(l,r)) return 1;
    if (!field.views) return 0;
    int ok=field.views==2 ? gx_lcd_submit_pair(&field.image.tex,field.width,field.height,l,r) :
        gx_lcd_submit_texture(&field.image.tex,0,0,field.width,field.height,1,l);
    if (!ok) field_snapshot();
    field.views=0;
    return ok;
}
