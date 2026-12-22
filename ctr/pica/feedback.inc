/* Compositing passes share the regular GX vertex program. Only the final
 * packed capture is mirrored back to the emulated bank. Raw scene colour
 * and the two most recent feedback images stay in GPU memory. */
typedef struct {
    C3D_Tex tex;
    C3D_RenderTarget *rt;
    int valid;
} PicaSurface;

typedef struct {
    PicaSurface layer;
    u8 map[32*24*2], chars[2][16384], palette[512];
    unsigned used, blocks[24], banks[24];
    u16 colors[256];
    int valid;
} TileCache;
static struct {
    PicaSurface world, history[2], seed;
    TileCache bg[2];
    PicaVertex *quad;
    u16 mirror[256*192] __attribute__((aligned(4)));
    int state, history_ok, current, downloaded, queued;
    int lazy, shown, missed; /* title: see pica_feedback_title */
    u8 *stale;               /* the bank lacks history[current] */
    C3D_Tex *previous_image;
    u8 *pending_bank;
} fx;

static unsigned tempo_captures;
unsigned ctr_tempo_capture_count(void)
{
    unsigned n=tempo_captures;
    tempo_captures=0;
    return n;
}

/* The title shows each capture from its texture, so its bank is filled only
 * when something else is about to read it. `missed` counts the updates since
 * the last capture, whose trail the next blend has to make up for. */
static int title_show(C3D_Tex *trail,int append);
void pica_feedback_title(int lazy,int missed)
{
    fx.lazy=lazy;
    fx.missed=missed;
}
int pica_feedback_shown(void) { return fx.shown; }
int pica_feedback_ready(void) { return fx.state>0 && fx.history_ok && !fx.pending_bank; }

/* The game can write through previously returned VRAM pointers. Check
 * every byte before reusing the resident trail, one ARM11 line per loop. */
static int feedback_matches(const u16 *bank)
{
    if (!CTR_TEMPO_ACTIVE) return !memcmp(fx.mirror,bank,sizeof fx.mirror);
    bank=__builtin_assume_aligned(bank,4);
    for (unsigned i=0;i<256*192;i+=16) {
        u32 diff=0;
        #pragma GCC unroll 8
        for (unsigned j=0;j<16;j+=2) {
            u32 a,b;
            memcpy(&a,bank+i+j,4);
            memcpy(&b,fx.mirror+i+j,4);
            diff|=a^b;
        }
        if (diff) return 0;
    }
    return 1;
}

/* Exchange the differing red and blue bits in each 16-bit lane. The
 * final OR sets both DS coverage bits, including the one crossed by
 * bit 16 during the right shift. Green remains unchanged. */
static inline u32 feedback_pair(u32 v)
{
    u32 change=(v^(v>>10))&0x003e003eu;
    v^=change^(change<<10);
    return 0x80008000u|(v>>1);
}

static void feedback_publish(u32 *restrict dst,const u32 *restrict src)
{
    #pragma GCC unroll 4
    for (unsigned i=0;i<256*192/2;++i) {
        u32 packed=feedback_pair(src[i]);
        memcpy(fx.mirror+i*2,&packed,sizeof packed);
        dst[i]=packed;
    }
}

static void release_surface(PicaSurface *s)
{
    if (s->rt) C3D_RenderTargetDelete(s->rt);
    if (s->valid) C3D_TexDelete(&s->tex);
    s->valid = 0;
    s->rt = NULL;
}

static void feedback_close(void)
{
    pica_feedback_finish(0);
    release_surface(&fx.world);
    release_surface(&fx.history[0]);
    release_surface(&fx.history[1]);
    release_surface(&fx.bg[0].layer);
    release_surface(&fx.bg[1].layer);
    release_surface(&fx.seed);
    if (fx.quad) linearFree(fx.quad);
    fx.quad = NULL;
}

static int make_surface(PicaSurface *s, int scene_tex, int render)
{
    GPU_TEXCOLOR mode = scene_tex ? GPU_RGBA8 : GPU_RGBA5551;
    s->valid = render ? C3D_TexInitVRAM(&s->tex,256,256,mode)
                      : C3D_TexInit(&s->tex,256,256,mode);
    if (!s->valid) return 0;
    C3D_TexSetFilter(&s->tex,GPU_NEAREST,GPU_NEAREST);
    C3D_TexSetWrap(&s->tex,GPU_CLAMP_TO_EDGE,GPU_CLAMP_TO_EDGE);
    if (!render) return 1;
    if (scene_tex)
        s->rt = C3D_RenderTargetCreateFromTex(&s->tex,GPU_TEXFACE_2D,0,GPU_RB_DEPTH24_STENCIL8);
    else
        s->rt = C3D_RenderTargetCreateFromTex(&s->tex,GPU_TEXFACE_2D,0,-1);
    return s->rt != NULL;
}

static int feedback_init(void)
{
    if (fx.state) return fx.state > 0;
    fx.state = -1;
    if (!access("cpucompose",R_OK)) return 0;
    fx.quad = linearAlloc(sizeof(PicaVertex)*12);
    if (!fx.quad || !make_surface(&fx.world,1,1) ||
        !make_surface(&fx.history[0],0,1) || !make_surface(&fx.history[1],0,1) ||
        !make_surface(&fx.seed,0,0) || !make_surface(&fx.bg[0].layer,0,0)) {
        feedback_close();
        fprintf(stderr,"PICA feedback allocation failed, using CPU capture\n");
        return 0;
    }
    static const unsigned ix[6]={0,1,2,0,2,3};
    for (unsigned i=0;i<6;i++) {
        float x=ix[i]==1 || ix[i]==2, y=ix[i]<2;
        fx.quad[i]=(PicaVertex){2*x-1,1-2*y,-.5f,1,x,1-.75f*y,2*x-1,255,255,255,31};
        /* The same rectangle over 320x192 texels of a 512x256 texture. */
        fx.quad[6+i]=fx.quad[i];
        fx.quad[6+i].u=.625f*x-.0625f;
    }
    GSPGPU_FlushDataCache(fx.quad,12*sizeof(*fx.quad));
    fx.state=1;
    fprintf(stderr,"PICA feedback ready, %lu KiB linear remaining\n",
            (unsigned long)linearSpaceFree()/1024);
    return 1;
}

/* A texture tile stores 8x8 pixels in Morton order. */
static inline unsigned tile_offset(unsigned x,unsigned y)
{
    static const u8 spread[8]={0,1,4,5,16,17,20,21};
    return (x&~7u)*8+(y&~7u)*256+spread[x&7]+2*spread[y&7];
}

/* The active image ends before the texture's clamp boundary. Linear
 * sampling at 240 lines reaches one texel past row 191. Extend that
 * row once per upload, including uploads cached at the lower resolution. */
static void flush_overlay(u16 *dst,unsigned first,unsigned end)
{
    if (end==24) {
        for (unsigned x=0;x<256;++x)
            dst[tile_offset(x,192)]=dst[tile_offset(x,191)];
        ++end;
    }
    GSPGPU_FlushDataCache(dst+first*2048,(end-first)*2048*sizeof(*dst));
}

static inline u16 pica_5551(unsigned v)
{
    return ((v&31)<<11) | ((v&0x3e0)<<1) | ((v&0x7c00)>>9) | 1;
}

/* Each pair of adjacent Morton texels comes from a single character
 * byte. Flips select the source row, byte and nibble order. */
static inline void tile_decode(u16 *dst,const u8 *src,const u16 *pal,unsigned entry)
{
    static const u8 pairs[32]={
        0,4,1,5,8,12,9,13,2,6,3,7,10,14,11,15,
        16,20,17,21,24,28,25,29,18,22,19,23,26,30,27,31
    };
    const unsigned flip=(entry&1024 ? 3:0)|(entry&2048 ? 28:0);
    const unsigned shift=entry&1024 ? 4:0;
    for (unsigned i=0;i<32;++i) {
        const unsigned v=src[pairs[i]^flip];
        dst[2*i]=pal[(v>>shift)&15];
        dst[2*i+1]=pal[(v>>(shift^4))&15];
    }
}

/* The live pages may change through saved VRAM pointers. Remember which
 * 32-byte characters changed so all references, including flipped copies,
 * get rebuilt. A map can also point into one of the character pages. */
static C3D_Tex *tile_texture(TileCache *tc, const PicaTileLayer *in)
{
    if (!tc->layer.valid) {
        tc->valid=0;
        if (!make_surface(&tc->layer,0,0)) return NULL;
    }
    static const u8 empty[1024]={0};
    /* Retain one dependency mask per screen row. Most of the 32 KiB
     * character area is unrelated to the visible HUD. Rebuild the mask
     * from the current map before validating any newly visible blocks. */
    unsigned rows=0;
    if (!tc->valid || memcmp(tc->map,in->map,sizeof tc->map)) {
        tc->used=0;
        for (unsigned y=0;y<24;y++) {
            const u8 *row=in->map+y*64;
            if (!tc->valid || memcmp(tc->map+y*64,row,64)) {
                rows|=1u<<y;
                unsigned blocks=0,banks=0;
                for (unsigned x=0;x<64;x+=2) {
                    unsigned entry=row[x]|row[x+1]<<8;
                    blocks|=1u<<((entry>>5)&31);
                    banks|=1u<<(entry>>12);
                }
                tc->blocks[y]=blocks;
                tc->banks[y]=banks;
            }
            tc->used|=tc->blocks[y];
        }
    }
    unsigned chars[32]={0},changed=0,palettes=0;
    for (unsigned seen=tc->used;seen;seen&=seen-1) {
        const unsigned block=__builtin_ctz(seen), page=block>>4, off=(block&15)*1024;
        const u8 *src=in->chars[page] ? in->chars[page]+off : empty;
        u8 *old=tc->chars[page]+off;
        if (!tc->valid) { memcpy(old,src,1024); continue; }
        if (!memcmp(old,src,1024)) continue;
        changed|=1u<<block;
        unsigned mask=0;
        for (unsigned j=0;j<32;++j) {
            if (!memcmp(old+32*j,src+32*j,32)) continue;
            memcpy(old+32*j,src+32*j,32);
            mask|=1u<<j;
        }
        chars[block]=mask;
    }
    if (!tc->valid || memcmp(tc->palette,in->palette,sizeof tc->palette)) {
        for (unsigned i=0;i<16;++i) {
            if (tc->valid && !memcmp(tc->palette+32*i+2,in->palette+32*i+2,30)) continue;
            palettes|=1u<<i;
            tc->colors[i*16]=0;
            for (unsigned j=i*16+1;j<i*16+16;++j)
                tc->colors[j]=pica_5551(in->palette[2*j]|in->palette[2*j+1]<<8);
        }
        memcpy(tc->palette,in->palette,sizeof tc->palette);
    }
    if (!changed && !palettes && !rows) return &tc->layer.tex;
    u16 *dst=tc->layer.tex.data;
    unsigned first=32*24,end=0;
    for (unsigned k=0;k<32*24;++k) {
        if (!(k&31) && !(rows&(1u<<(k>>5))) &&
            !(tc->blocks[k>>5]&changed) && !(tc->banks[k>>5]&palettes)) {
            k+=31;
            continue;
        }
        unsigned entry=in->map[2*k]|in->map[2*k+1]<<8;
        if (tc->valid && tc->map[2*k]==in->map[2*k] && tc->map[2*k+1]==in->map[2*k+1] &&
            !(chars[(entry>>5)&31]&(1u<<(entry&31))) && !(palettes&(1u<<(entry>>12))))
            continue;
        tc->map[2*k]=in->map[2*k];
        tc->map[2*k+1]=in->map[2*k+1];
        const u8 *src=tc->chars[(entry>>9)&1]+(entry&511)*32;
        const u16 *pal=tc->colors+((entry>>8)&240);
        tile_decode(dst+k*64,src,pal,entry);
        if (!end) first=k;
        end=k+1;
        if (k>=32*23) {
            for (unsigned x=(k&31)*8;x<(k&31)*8+8;++x)
                dst[tile_offset(x,192)]=dst[tile_offset(x,191)];
            end+=32;
        }
    }
    /* A single cache operation spans the touched Morton tiles, including
     * the filter guard row only when the last visible tile row changed. */
    if (end) GSPGPU_FlushDataCache(dst+first*64,(end-first)*64*sizeof(*dst));
    tc->valid=1;
    return &tc->layer.tex;
}

static C3D_Tex *feedback_source(const u16 *bank)
{
    if (fx.history_ok && feedback_matches(bank))
        return &fx.history[fx.current].tex;
    fx.stale=NULL;           /* the game wrote its own image */
    u16 *dst=fx.seed.tex.data;
    for (unsigned y=0;y<192;++y)
        for (unsigned x=0;x<256;++x) {
            u16 v=bank[y*256+x];
            dst[tile_offset(x,y)]=(v&0x8000) ? pica_5551(v) : 1;
        }
    GSPGPU_FlushDataCache(dst,sizeof fx.mirror);
    return &fx.seed.tex;
}

static void feedback_rect(C3D_Tex *tex)
{
    C3D_TexBind(0,tex);
    C3D_DrawArrays(GPU_TRIANGLES,0,6);
}

static void feedback_transfer(PicaSurface *next)
{
    C3D_SyncDisplayTransfer(next->rt->frameBuf.colorBuf,GX_BUFFER_DIM(256,192),
        readback,GX_BUFFER_DIM(256,192),GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB5A1) |
                                         GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB5A1));
}

int pica_feedback(unsigned used, const PicaTileLayer *overlay, unsigned backdrop,
                  unsigned weight, unsigned char *bank)
{
    if (fx.pending_bank || scene.width!=256 || scene.height!=192 || !bank ||
        ((uintptr_t)bank&3) || !feedback_init()) return 0;
    C3D_Tex *history=feedback_source((const u16*)bank);
    C3D_Tex *fg=overlay ? tile_texture(&fx.bg[0],overlay) : NULL;
    if (overlay && !fg) return 0;
    PicaSurface *next=&fx.history[fx.current^1];
    can_reuse=0;
    if (!C3D_FrameBegin(0)) return 0;
    C3D_RenderTargetClear(fx.world.rt,C3D_CLEAR_ALL,scene.clear,0);
    C3D_RenderTargetClear(next->rt,C3D_CLEAR_COLOR,backdrop,0);
    C3D_FrameDrawOn(fx.world.rt);
    C3D_AlphaTest(true,GPU_GREATER,scene.alpha);
    battle_prepare_draw();
    flush_geometry(used);
    draw_eye(64,0);

    /* Apply the palette backdrop only to transparent 3D pixels. The BG
     * texture is an independent screen-space layer with a binary mask. */
    C3D_FrameDrawOn(next->rt);
    C3D_SetViewport(0,64,256,192);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,0,0);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false,GPU_ALWAYS,GPU_WRITE_COLOR);
    C3D_AlphaTest(true,GPU_GREATER,0);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_ONE,GPU_ZERO,GPU_ONE,GPU_ZERO);
    C3D_FVUnifSet(GPU_VERTEX_SHADER,eye_uniform,1,0,0,0);
    C3D_BufInfo *b=C3D_GetBufInfo();
    BufInfo_Init(b);
    BufInfo_Add(b,fx.quad,sizeof(*fx.quad),3,0x210);
    C3D_TexEnv *env=C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env,C3D_Both,GPU_TEXTURE0,0,0);
    C3D_TexEnvFunc(env,C3D_Both,GPU_REPLACE);
    feedback_rect(&fx.world.tex);
    if (fg) feedback_rect(fg);
    /* The old image's share. Blended every update its mean age is
     * share/(1-share) updates. Keep that age when some were skipped. */
    float share=weight/16.f;
    share/=share+(1+fx.missed)*(1.f-share);
    C3D_BlendingColor((unsigned)(share*256.f+.5f)*0x01010101u);
    /* DS capture truncates the weighted 5-bit channels. RGB5A1 rounds.
     * Centre the quantisation bins in the TEV before blending history. */
    if (weight==4 || weight==8) {
        env=C3D_GetTexEnv(0);
        C3D_TexEnvSrc(env,C3D_RGB,GPU_TEXTURE0,GPU_CONSTANT,0);
        C3D_TexEnvColor(env,(unsigned)((weight==4 ? 3.f : 2.f)/share+.5f)*0x010101u);
        C3D_TexEnvFunc(env,C3D_RGB,GPU_SUBTRACT);
    }
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_CONSTANT_ALPHA,
                   GPU_ONE_MINUS_CONSTANT_ALPHA,GPU_ONE,GPU_ZERO);
    feedback_rect(history);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,
                   GPU_ONE_MINUS_SRC_ALPHA,GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    b=C3D_GetBufInfo();
    BufInfo_Init(b);
    BufInfo_Add(b,vertices,sizeof(*vertices),3,0x210);
    /* In-frame transfers are ordered on the same GX queue. Flush the
     * render target, then let the readback overlap lower LCD and audio.
     * Nothing writes the old DS bank until pica_feedback_finish. */
    fx.lazy=fx.lazy && C3Di_RenderQueueWaitDone && history!=&fx.seed.tex;
    fx.shown=fx.lazy && title_show(&next->tex,1);
    fx.queued=!fx.lazy && CTR_TEMPO_ACTIVE && C3Di_RenderQueueWaitDone;
    if (fx.queued) {
        C3D_FrameSplit(GX_CMDLIST_FLUSH);
        feedback_transfer(next);
        if (ctr_collect) ++tempo_captures;
    }
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
    fx.previous_image=history==&fx.seed.tex ? NULL : history;
    fx.pending_bank=bank;
    fx.downloaded=0;
    return 1;
}

/* Queue work first. Finish before the game, screenshots or any other GPU
 * pass can access these buffers. The CPU can use the old bank meanwhile. */
void pica_feedback_wait(void)
{
    if (!fx.pending_bank || fx.downloaded) return;
    if (fx.lazy) { C3Di_RenderQueueWaitDone(); return; }
    if (fx.queued) {
        C3Di_RenderQueueWaitDone();
        fx.queued=0;
    } else feedback_transfer(&fx.history[fx.current^1]);
    GSPGPU_InvalidateDataCache(readback,sizeof fx.mirror);
    fx.downloaded=1;
}

/* Fill the bank with the newest finished capture. Safe while the next one
 * is still drawing: that goes to the other surface. */
void pica_feedback_sync(void)
{
    u8 *bank=fx.stale;
    if (!bank) return;
    fx.stale=NULL;
    /* The game may already have filled this memory with something new. */
    if (!feedback_matches((const u16 *)bank)) { fx.history_ok=0; return; }
    C3Di_RenderQueueWaitDone();
    feedback_transfer(&fx.history[fx.current]);
    GSPGPU_InvalidateDataCache(readback,sizeof fx.mirror);
    feedback_publish(__builtin_assume_aligned(bank,4),readback);
}

void pica_feedback_finish(int commit)
{
    u8 *bank=fx.pending_bank;
    if (!bank) return;
    if (fx.lazy) {
        /* The LCD finish waits for this queue. Without one, wait here:
         * the next swap reuses the vertices. */
        if (!fx.shown) C3Di_RenderQueueWaitDone();
        fx.lazy=fx.shown=0;
        fx.pending_bank=NULL;
        if (!commit) { fx.previous_image=NULL; return; }
        fx.current^=1;
        fx.stale=bank;
        return;
    }
    pica_feedback_wait();
    fx.pending_bank=NULL;
    if (!commit) { fx.previous_image=NULL; return; }
    fx.stale=NULL;
    /* Convert two RGB5A1 texels at a time. Mask both lanes after shifting
     * to prevent colour bits from leaking into the adjacent pixel. */
    /* The DS bank and the change detector need the same bytes. Write
     * both from registers instead of rereading the entire 96 KiB mirror. */
    u32 *dst=__builtin_assume_aligned(bank,4);
    if (CTR_TEMPO_ACTIVE) feedback_publish(dst,readback);
    else for (unsigned i=0;i<256*192/2;++i) {
        const u32 v=readback[i];
        const u32 packed=0x80008000u | ((v>>11)&0x001f001fu) |
            ((v>>1)&0x03e003e0u) | ((v&0x003e003eu)<<9);
        memcpy(fx.mirror+i*2,&packed,sizeof packed);
        dst[i]=packed;
    }
    fx.current^=1;
    fx.history_ok=1;
}

void pica_history_display(int enable)
{
    if (!enable) fx.previous_image=NULL;
}
