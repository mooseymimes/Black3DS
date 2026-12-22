/* The scrolling rear plane selects one of two already rounded DS colours.
 * Store the selector in destination alpha. This avoids emulating 5-bit
 * saturating DS arithmetic with approximate 8-bit PICA blend constants. */
#include "menu.h"
typedef struct {
    C3D_Tex base[2], mask, objects;
} MenuTextures;
static MenuTextures menu_tex[2];

static void menu_close(void)
{
    gx_lcd_finish();
    for (unsigned i=0;i<2;++i) {
        MenuTextures *t=menu_tex+i;
        C3D_Tex *a[]={t->base,t->base+1,&t->mask,&t->objects};
        for (unsigned j=0;j<4;++j) if (a[j]->data) C3D_TexDelete(a[j]);
    }
}

static int menu_texture(C3D_Tex *tex, int mask)
{
    if (tex->data) return 1;
    const unsigned reserve=256*1024+(mask ? 65536 : 262144);
    if (linearSpaceFree()<reserve || !C3D_TexInit(tex,256,256,mask ? GPU_A8 : GPU_RGBA8)) {
        /* The overworld may still own most of linear RAM on first open.
         * Never recycle a texture referenced by the staged GX scene. */
        for (unsigned i=0;i<CACHE_SIZE;++i)
            if (cache[i].epoch && cache[i].epoch!=epoch) {
                ctr_bind_discard(cache+i);
                can_reuse=0;
            }
        if (linearSpaceFree()<reserve || !C3D_TexInit(tex,256,256,mask ? GPU_A8 : GPU_RGBA8))
            return 0;
    }
    C3D_TexSetFilter(tex,GPU_NEAREST,GPU_NEAREST);
    C3D_TexSetWrap(tex,GPU_REPEAT,GPU_REPEAT);
    return 1;
}

int gx_menu_buffers(MenuLayers *layers,unsigned dual,unsigned sprites)
{
    static int registered;
    if (fx.previous_image || fx.pending_bank || !lcd_open() ||
        (sprites && !feedback_init())) return 0;
    if (!registered) {
        if (atexit(menu_close)) return 0;
        registered=1;
    }
    for (unsigned i=0;i<2;++i) {
        MenuTextures *t=menu_tex+i;
        MenuLayers *p=layers+i;
        if (!menu_texture(t->base,0) ||
            ((dual>>i)&1 && (!menu_texture(t->base+1,0) || !menu_texture(&t->mask,1))) ||
            (p->gx && !menu_texture(&t->objects,0))) return 0;
        p->base[0]=t->base[0].data;
        p->base[1]=t->base[1].data;
        p->mask=t->mask.data;
    }
    /* Both base layers and the GX foreground take precedence. An
     * optional independent cursor layer must never evict scene data. */
    for (unsigned i=0;i<2;++i) if ((sprites>>i)&1) {
        C3D_Tex *t=&menu_tex[i].objects;
        if (!t->data && linearSpaceFree()>=1024*1024 &&
            C3D_TexInit(t,256,256,GPU_RGBA8)) {
            C3D_TexSetFilter(t,GPU_NEAREST,GPU_NEAREST);
            C3D_TexSetWrap(t,GPU_REPEAT,GPU_REPEAT);
        }
        layers[i].sprites=t->data;
    }
    return 1;
}

static unsigned menu_flush(MenuLayers *p,void *pixels,const unsigned *columns,unsigned rows)
{
    MenuSpan ranges[2];
    unsigned count=menu_spans(columns,rows,ranges),tiles=0;
    for (unsigned i=0;i<count;++i) {
        unsigned n=ranges[i].end-ranges[i].first;
        GSPGPU_FlushDataCache((u8 *)pixels+256*ranges[i].first,256*n);
        tiles+=n;
    }
    p->flushed_tiles+=tiles;
    p->flush_calls+=count;
    return (tiles+31)/32;
}

static void menu_quad(C3D_Tex *tex,unsigned first)
{
    C3D_TexBind(0,tex);
    C3D_DrawArrays(GPU_TRIANGLES,first,6);
}

static void menu_draw_screen(const MenuLayers *p, MenuTextures *t,unsigned mask_quad)
{
    C3D_AlphaTest(false,GPU_ALWAYS,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,GPU_ZERO,GPU_ONE,GPU_ZERO);
    /* Reset the TEV constant used by a fade on the other LCD. */
    lcd_channels(false);
    if (p->fill) {
        C3D_TexEnv *env=C3D_GetTexEnv(0);
        C3D_TexEnvSrc(env,C3D_Both,GPU_CONSTANT,0,0);
        C3D_TexEnvColor(env,p->fill);
        C3D_DrawArrays(GPU_TRIANGLES,0,6);
        return;
    }
    if (p->rolling) {
        menu_quad(t->base+1,mask_quad);
        C3D_AlphaTest(true,GPU_GREATER,0);
        menu_quad(t->base,0);
    } else if (p->dual) {
        menu_quad(&t->mask,mask_quad);
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE_MINUS_DST_ALPHA,GPU_ZERO,
                       GPU_ZERO,GPU_ONE);
        menu_quad(t->base,0);
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_DST_ALPHA,GPU_ONE,GPU_ONE,GPU_ZERO);
        menu_quad(t->base+1,0);
    } else menu_quad(t->base,0);
    if (p->gx || p->objects) {
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,GPU_ZERO,GPU_ONE,GPU_ZERO);
        C3D_AlphaTest(true,GPU_GREATER,0);
        if (p->gx) menu_quad(&fx.world.tex,0);
        if (p->objects) menu_quad(&t->objects,0);
    }
    if (p->master) {
        /* The same final blend as the wide field pass. A fade-only
         * change needs no tile decode or surface transfer from the CPU. */
        C3D_AlphaTest(false,GPU_ALWAYS,0);
        C3D_TexEnv *env=C3D_GetTexEnv(0);
        C3D_TexEnvSrc(env,C3D_Both,GPU_CONSTANT,0,0);
        C3D_TexEnvColor(env,(p->master>>14)==1 ? 0xffffffffu : 0xff000000u);
        C3D_BlendingColor((((p->master&31)*255u+8u)/16u)<<24);
        C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_CONSTANT_ALPHA,
                       GPU_ONE_MINUS_CONSTANT_ALPHA,GPU_ZERO,GPU_ONE);
        C3D_DrawArrays(GPU_TRIANGLES,0,6);
    }
}

/* Draw both screens before queuing either transfer when two scratch
 * attachments are available. The one-target path must transfer the
 * upper LCD before reusing its buffer for the lower screen. */
int gx_menu_draw(MenuLayers *layers,unsigned upper,unsigned used,void *top,void *bottom)
{
    if (!top || !bottom || top==bottom || !lcd_open() ||
        (used && (!feedback_init() || scene.width!=256 || scene.height!=192))) return 0;
    if (!C3D_FrameBegin(0)) return 0;
    if (used) {
        can_reuse=0;
        C3D_RenderTargetClear(fx.world.rt,C3D_CLEAR_ALL,scene.clear,0);
        C3D_FrameDrawOn(fx.world.rt);
        C3D_AlphaTest(true,GPU_GREATER,scene.alpha);
        flush_geometry(used);
        draw_eye(64,0);
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
    }
    lcd.w=0; /* invalidate the shared LCD vertices */
    lcd_quad(lcd.quads,0,0,1,1,0,0,256,192,256,256);
    for (unsigned i=0;i<2;++i) {
        MenuLayers *p=layers+i;
        p->uploads=menu_flush(p,p->base[0],p->tiles,p->bands);
        if (p->dual || p->rolling) {
            if (p->rolling) {
                if (p->mask_dirty) {
                    GSPGPU_FlushDataCache(p->base[1],4*65536);
                    p->uploads+=32;
                    p->flushed_tiles+=1024; ++p->flush_calls;
                }
            } else {
                p->uploads+=menu_flush(p,p->base[1],p->tiles,p->bands);
                if (p->mask_dirty) {
                    GSPGPU_FlushDataCache(p->mask,65536);
                    p->uploads+=8;
                    p->flushed_tiles+=256; ++p->flush_calls;
                }
            }
            lcd_quad(lcd.quads+6+6*i,0,0,1,1,p->scroll_x,p->scroll_y,256,192,256,256);
        }
        p->uploads+=menu_flush(p,p->sprites,p->obj_tiles,p->obj_bands);
    }
    GSPGPU_FlushDataCache(lcd.quads,18*sizeof(PicaVertex));
    C3D_FrameBufClear(&lcd.fb,C3D_CLEAR_COLOR,0,0);
    C3D_BufInfo orig=*C3D_GetBufInfo();
    C3D_TexEnv saved_env[3];
    for (int i=0;i<3;++i) saved_env[i]=*C3D_GetTexEnv(i);
    C3D_SetBufInfo(&lcd.buffers);
    C3D_SetFrameBuf(&lcd.fb);
    C3D_SetViewport(0,40,240,320);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,240,400);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,eye_uniform,1,0,0,0);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false,GPU_ALWAYS,GPU_WRITE_COLOR);
    menu_draw_screen(layers+upper,menu_tex+upper,6+6*upper);
    const int paired=lcd.second_lower.colorBuf!=NULL;
    if (!paired) {
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
        lcd_transfer(top);
    }
    C3D_SetFrameBuf(paired ? &lcd.second_lower : &lcd.lower_fb);
    C3D_SetViewport(0,0,240,320);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,240,320);
    menu_draw_screen(layers+!upper,menu_tex+!upper,6+6*!upper);
    lcd.pending=bottom;
    lcd.lower_pending=true;
    lcd.queued_transfer=C3Di_RenderQueueWaitDone!=NULL;
    if (lcd.queued_transfer) {
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
        if (paired) {
            lcd_transfer(top);
            lcd_transfer_from(lcd.second_lower.colorBuf,lcd.pending,320);
        } else lcd_transfer_height(lcd.pending,320);
    }
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
    C3D_SetBufInfo(&orig);
    for (int i=0;i<3;++i) C3D_SetTexEnv(i,&saved_env[i]);
    C3D_AlphaTest(false,GPU_ALWAYS,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    return 1;
}
