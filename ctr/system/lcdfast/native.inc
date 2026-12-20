/* LCD-only path. Never publish this cache to DS capture/feedback, either
 * stereo eye, or a software screen requested by a diagnostic tool. */
#include "present/gx/menu.h"

enum { MENU_ALL=(1u<<24)-1 };
typedef struct {
    CtrTextPlane plane[4];
    unsigned valid, control, alpha, dual, objects;
    unsigned char index[SCREEN_PX], priority[SCREEN_PX], semi[SCREEN_PX];
    u16 colors[512];
    u32 palette_bands[512];
    u16 rear[2];
    unsigned mask_valid, window_mask, rolling, catalog;
    u32 *samples;
    u8 window[SCREEN_PX],used[256];
} NativeMenuCache;
static NativeMenuCache *native_cache[2];

static inline unsigned menu_offset(unsigned x,unsigned y)
{
    static const u8 spread[8]={0,1,4,5,16,17,20,21};
    return (x&~7u)*8+(y&~7u)*256+spread[x&7]+2*spread[y&7];
}

static inline unsigned menu_rgba(u16 v);

/* Summary's scrolling map uses two entries. Resolve the two possible DS
 * blends once, then only the A8 selector moves. Verify the complete wrap
 * period, including tiles temporarily below the visible area. */
static int menu_selector(NativeMenuCache *s,MenuLayers *p,const G2dBgLayer *bg,
                         unsigned nbg, const Engine *e,int opaque)
{
    CtrTextPlane *c=s->plane+nbg;
    if (!p->mask || !bg->wrap || bg->screen_size!=G2D_BG_SIZE_256x256 ||
        bg->nscr->count!=1024) return 0;
    p->scroll_x=bg->hofs&255;
    p->scroll_y=bg->vofs&255;
    const unsigned mode=nbg+4*opaque;
    int same=1;
    if (opaque) for (unsigned k=0;k<256;++k)
        if (s->colors[k]!=(bw_rd16(e->bg_pal_raw+2*k)&32767) && s->used[k]) same=0;
    if (s->mask_valid==mode && same &&
        !memcmp(c->map,bg->nscr->entries,2048) &&
        !memcmp(c->tiles,bg->ncgr->tile_data,sizeof c->tiles)) return 1;
    s->mask_valid=0;
    memset(s->used,0,sizeof s->used);
    c->valid=0;
    G2dBgLayer full=*bg;
    full.hofs=full.vofs=0;
    unsigned n=0;
    for (unsigned y=0;y<256;++y) {
        u16 row[256];
        if (!g2d_bg_row(&full,y,256,row)) memset(row,0,sizeof row);
        for (unsigned x=0;x<256;++x) {
            unsigned v=row[x] ? row[x]-1 : 0;
            if (opaque) {
                s->used[v]=1;
                p->base[1][menu_offset(x,y)]=menu_rgba(bw_rd16(e->bg_pal_raw+2*v));
                continue;
            }
            if (!n) { s->rear[0]=s->rear[1]=v; n=1; }
            if (v!=s->rear[0] && v!=s->rear[1]) {
                if (n==2) return 0;
                s->rear[1]=v;
                n=2;
            }
            p->mask[menu_offset(x,y)]=v==s->rear[0] ? 0 : 255;
        }
    }
    memcpy(c->map,bg->nscr->entries,2048);
    memcpy(c->tiles,bg->ncgr->tile_data,sizeof c->tiles);
    s->mask_valid=mode;
    p->mask_dirty=1;
    return 1;
}

static inline unsigned menu_rgba(u16 v)
{
    G2dColor c=bgr555(v);
    return ((u32)c.r<<24)|((u32)c.g<<16)|((u32)c.b<<8)|255;
}

/* Independent products are at most 992, so adjacent channels do not
 * carry across the ten-bit lanes. This is the DS's clamped 5-bit sum. */
static inline unsigned menu_mix(unsigned a,unsigned b,unsigned eva,unsigned evb)
{
    u32 v=a*eva+b*evb;
    u32 rgb=(v>>4)&0x01f07c1fu;
    rgb|=((v>>9)&0x00100401u)*31;
    return menu_rgba((rgb&31)|((rgb>>5)&992)|((rgb>>10)&31744));
}

typedef struct {
    unsigned colors[512], raw[512], mix[2][512];
    const u8 *plane[4];
    unsigned order[4],rank[4],count,blend,eva,evb,windows[2],rear,catalog;
} NativeMenuPalette;

/* Choose the two frontmost nonzero samples, with OBJ ahead on ties.
 * Rank also preserves the BG number tie-break. The GPU inserts opaque
 * GX at priority zero between this layer and the front sprite batch. */
static inline unsigned menu_sample(const NativeMenuPalette *m,NativeMenuCache *s,
                                   unsigned at,unsigned obj,unsigned rear,unsigned variant,
                                   unsigned mask,unsigned band)
{
    unsigned first=5,second=5,a=0,b=0;
    unsigned op=obj ? s->priority[at]*8 : 32;
    for (unsigned j=0;j<m->count;++j) {
        unsigned n=m->order[j];
        if (!(mask&(1u<<n))) continue;
        unsigned idx=m->plane[n] ? m->plane[n][at] : rear;
        if (!idx) continue;
        if (first==5) { first=n; a=idx; }
        else { second=n; b=idx; break; }
    }
    if (obj && (mask&16)) {
        if (first==5 || op<m->rank[first]) {
            b=a; second=first;
            a=256+obj; first=4;
        } else if (second==5 || op<m->rank[second]) {
            b=256+obj; second=4;
        }
    }
    if (m->catalog && first==3) return 0;
    s->palette_bands[a]|=band;
    if ((mask&32) && ((m->blend>>8)&(1u<<second)) &&
        ((first==4 && s->semi[at]) || ((m->blend&64) && (m->blend&(1u<<first))))) {
        if (m->catalog && second==3) return (a+1)<<8;
        s->palette_bands[b]|=band;
        if (second==m->rear) return m->mix[variant][a];
        return menu_mix(m->raw[a],m->raw[b],m->eva,m->evb);
    }
    return m->colors[a];
}

/* The Pokedex OBJ window exposes a many-colour scrolling BG3. Cache
 * priority decisions separately from the horizontal scroll. An opaque
 * word is final. Zero selects BG3, and an index in the high bytes selects
 * a first target to blend with BG3 if it is present. */
static void menu_catalog(const NativeMenuPalette *m,NativeMenuCache *s,
                         MenuLayers *p,unsigned dx,unsigned changed)
{
    const u8 *bg=s->plane[3].index;
    for (unsigned y=0;y<192;++y) {
        unsigned base=256*y,full=(changed>>(y>>3))&1;
        for (unsigned x=0;x<256;++x) {
            unsigned word=s->samples[base+x];
            if (!(word&255)) {
                unsigned rear=bg[base+((x+dx)&255)];
                if (!word) word=m->colors[rear];
                else {
                    unsigned a=(word>>8)-1;
                    word=rear ? menu_mix(m->raw[a],m->raw[rear],m->eva,m->evb) : m->colors[a];
                }
            } else if (!full) continue;
            p->base[0][menu_offset(x,y)]=word;
        }
    }
    p->bands=MENU_ALL;
}

static int menu_prepare(Engine *e,NativeMenuCache *s,MenuLayers *p,unsigned selector)
{
    NativeMenuPalette m={0};
    const unsigned dc=e->dispcnt,alpha=reg32(e,REG_BLDCNT);
    unsigned dirty=MENU_ALL;
    int window=(dc&0x8000)!=0;
    if (e->unsup || e->obj_rgb || e->obj_ext_colors || e->n_rasters || e->n_abgs ||
        (e->layer3d.enabled && (e->layer3d.priority || e->layer3d.hofs))) return 0;
    m.blend=alpha&65535;
    m.eva=(alpha>>16)&31; if (m.eva>16) m.eva=16;
    m.evb=(alpha>>24)&31; if (m.evb>16) m.evb=16;
    m.windows[0]=window ? reg16(e,REG_WINOUT)&63 : 63;
    m.windows[1]=(reg16(e,REG_WINOUT)>>8)&63;
    unsigned key=dc&0x00ffffffu, diff=0;
    m.rear=6;
    if (!e->main && dc==0x00219f10u && reg32(e,12)==0x1c1b1d12 &&
        alpha==0x0a060844 && !e->bgs[3].vofs) {
        if (!s->samples) s->samples=malloc(SCREEN_PX*sizeof(*s->samples));
        m.catalog=s->samples!=NULL;
    }
    unsigned scroll=(dc&0x800) ? 3 : 2;
    const int opaque=!window && !m.blend && e->bgs[scroll].priority==3;

    for (unsigned n=0;n<4;++n) {
        const G2dBgLayer *bg=e->bgs+n;
        if (!bg->enabled) continue;
        if (!bg->nscr || bg->nscr->count>4096 || !bg->ncgr ||
            bg->ncgr->bytes_per_tile!=32 || bg->ncgr->tile_data_size<32768) return 0;
        if (n==scroll && selector && menu_selector(s,p,bg,n,e,opaque)) {
            if (p->mask_dirty) diff=MENU_ALL;
            if (opaque) {
                p->rolling=1;
                continue;
            }
            m.rear=n;
            p->dual=1;
        }
        unsigned j=m.count++;
        m.rank[n]=bg->priority*8+1+n;
        while (j && m.rank[m.order[j-1]]>m.rank[n]) {
            m.order[j]=m.order[j-1];
            --j;
        }
        m.order[j]=n;
        key|=bg->priority<<(24+2*n);
        if (n==m.rear) continue;
        if (s->mask_valid && (s->mask_valid&3)==n) s->mask_valid=0;
        CtrTextPlane *c=s->plane+n;
        if (m.catalog && n==3) {
            G2dBgLayer unshifted=*bg;
            unshifted.hofs=0;
            ctr_plane_indices(c,&unshifted);
            c->dirty=0;
            continue;
        }
        m.plane[n]=ctr_plane_indices(c,bg);
        diff|=c->dirty;
        c->dirty=0;
    }
    if (s->valid && s->control==key && s->alpha==alpha && s->dual==p->dual &&
        s->rolling==p->rolling && s->catalog==m.catalog && (!window || s->window_mask==reg16(e,REG_WINOUT)))
        dirty=diff&MENU_ALL;
    s->rolling=p->rolling;
    s->catalog=m.catalog;
    s->window_mask=reg16(e,REG_WINOUT);
    s->valid=0;
    s->control=key; s->alpha=alpha; s->dual=p->dual;
    for (unsigned i=0;i<512;++i) {
        unsigned v=bw_rd16(e->bg_pal_raw+2*i)&32767;
        if (s->colors[i]!=v) dirty|=s->palette_bands[i];
        s->colors[i]=v;
        m.raw[i]=(v&31)|((v&992)<<5)|((v&31744)<<10);
        m.colors[i]=menu_rgba(v);
    }
    const u8 *src[]={e->obj_index,e->obj_prio,e->obj_semi,e->objwin};
    u8 *dst[]={s->index,s->priority,s->semi,s->window};
    for (unsigned n=0;n<3u+window;++n) for (unsigned row=0;row<24;++row) {
        unsigned off=row*2048,bit=1u<<row;
        if ((dirty&bit) || memcmp(dst[n]+off,src[n]+off,2048)) {
            memcpy(dst[n]+off,src[n]+off,2048);
            dirty|=bit;
        }
    }
    if (p->rolling) m.colors[0]=0;  /* transparent hole for the rear */
    if (dirty) {
        for (unsigned i=0;i<512;++i) {
            s->palette_bands[i]&=~dirty;
            if (p->dual) for (unsigned k=0;k<2;++k)
                m.mix[k][i]=menu_mix(m.raw[i],m.raw[s->rear[k]],m.eva,m.evb);
        }
    }
    s->objects&=~dirty;
    for (unsigned rows=dirty;rows;rows&=rows-1) {
        unsigned row=__builtin_ctz(rows),bit=1u<<row;
        for (unsigned y=row*8;y<row*8+8;++y) for (unsigned x=0;x<256;++x) {
            unsigned at=256*y+x, off=menu_offset(x,y);
            unsigned obj=s->index[at],mask=m.windows[window && e->objwin && e->objwin[at]];
            unsigned sprite=0;
            if (obj && !s->priority[at] && (mask&16)) {
                /* A translucent sprite above opaque GX may target the
                 * model itself. Keep the full stack in that case. */
                if (p->gx && (s->semi[at] || (m.blend&16))) return 0;
                if (!s->semi[at] && !(m.blend&16) && p->sprites) {
                    s->palette_bands[256+obj]|=bit;
                    s->objects|=bit;
                    sprite=m.colors[256+obj];
                    obj=0;
                }
            }
            if (p->sprites) p->sprites[off]=sprite;
            if (m.catalog) s->samples[at]=menu_sample(&m,s,at,obj,1,0,mask,bit);
            else p->base[0][off]=menu_sample(&m,s,at,obj,s->rear[0],0,mask,bit);
            if (p->dual) p->base[1][off]=menu_sample(&m,s,at,obj,s->rear[1],1,mask,bit);
        }
    }
    p->objects=!!s->objects;
    p->bands=dirty;
    if (m.catalog) menu_catalog(&m,s,p,e->bgs[3].hofs,dirty);
    p->obj_bands=p->sprites ? dirty : 0;
    s->valid=1;
    return 1;
}

/* Text-only engines. Exclude capture, affine, colour windows other than
 * the known Pokedex OBJ window, forced blank and brightness changes. */
static int menu_supported(const u8 *io,unsigned main)
{
    unsigned dc=bw_rd32(io),blend=bw_rd16(io+REG_BLDCNT);
    if ((dc&0xc0037097u)!=0x00011010u || (blend&0x80) ||
        ctr_lcd_brightness(bw_rd16(io+REG_MASTER_BRIGHT)) ||
        ((dc&0x8000) && (main || dc!=0x00219f10u)) ||
        ((dc&8) && (!main || (bw_rd16(io+8)&3) || (bw_rd16(io+16)&511)))) return 0;
    for (unsigned i=0;i<4;++i)
        if ((dc&(256u<<i)) && (bw_rd16(io+8+2*i)&
            ((bw_rd16(io+REG_MOSAIC)&255) ? 0xc0u : 0x80u))) return 0;
    return 1;
}

typedef struct {
    const G2dHwState *hw;
    MenuLayers p[2];
    unsigned selector;
    int ok[2];
} NativeMenuJobs;

#include "system/lcdfast/menu_inputs.inc"

static void menu_job(void *arg,unsigned i)
{
    NativeMenuJobs *j=arg;
    NativeMenuCache *s=native_cache[i];
    MenuLayers *p=j->p+i;
    const u8 *io=j->hw->io+(i ? REG_SUB_BASE : 0);
    unsigned rear=(s->rolling || s->dual) ? (s->mask_valid&3) : 0;
    if (menu_unchanged(j->hw,i,rear) && s->valid) {
        p->dual=s->dual;
        p->rolling=s->rolling;
        p->objects=!!s->objects;
        if (rear) {
            p->scroll_x=io[16+4*rear];
            p->scroll_y=io[18+4*rear];
        }
        j->ok[i]=1;
        return;
    }
    Engine *e=calloc(1,sizeof *e);
    if (!e) return;
    e->hw=j->hw;
    e->main=i==0;
    e->scale=1;
    e->exp_slot=-1;
    e->io=e->hw->io+(i ? REG_SUB_BASE : 0);
    e->dispcnt=bw_rd32(e->io);
    /* build_bgs only records the GX pointer. The data stays in fx.world. */
    if (!alloc_engine(e) && !build_bgs(e,j->p[i].gx ? e->io : NULL)) {
        /* Pooled software engines leave the metadata of transparent
         * pixels untouched. Keep it deterministic for dirty comparisons. */
        memset(e->obj_prio,0,SCREEN_PX);
        memset(e->obj_semi,0,SCREEN_PX);
        if (!build_objs(e))
            j->ok[i]=menu_prepare(e,native_cache[i],j->p+i,(j->selector>>i)&1);
    }
    engine_free(e);
    free(e);
}

static int ctr_native_menu(void)
{
    if (!ctr_menu_allowed() || g_gpu_export || g_bg_only || g_shift_x || g_shift_y ||
        g_obj_dx || g_obj_dy || g_hide_main_bgs || g_zero_out || g_shared_main) return 0;
    G2dHwState hw;
    g2d_hw_state_from_dsmem(&hw);
    if (!hw.io || !hw.oam || !hw.pal) return 0;
    NativeMenuJobs j={0};
    unsigned upper=!(bw_rd16(hw.io+REG_POWCNT1)&0x8000);
    /* A full master fade covers the complete graphics output. During
     * overlay loads both engines often keep animating behind it. */
    for (unsigned i=0;i<2;++i) {
        const u8 *io=hw.io+(i ? REG_SUB_BASE : 0);
        unsigned mb=ctr_lcd_brightness(bw_rd16(io+REG_MASTER_BRIGHT));
        if ((mb&31)==16 && (bw_rd32(io)&0x30080u)==0x10000u)
            j.p[i].fill=(mb>>14)==1 ? 0xffffffffu : 0xff000000u;
    }
    if (j.p[0].fill && j.p[1].fill) return ctr_menu_submit(j.p,upper,0);
    if (!menu_supported(hw.io,1) || !menu_supported(hw.io+REG_SUB_BASE,0)) return 0;
    j.p[0].fill=j.p[1].fill=0;
    j.hw=&hw;
    unsigned used=0;
    if ((bw_rd32(hw.io)&0x108)==0x108) {
        if (!ctr_menu_scene(&used)) return 0;
        j.p[0].gx=1;
    }
    for (unsigned i=0;i<2;++i) {
        const u8 *io=hw.io+(i ? REG_SUB_BASE : 0);
        if (((bw_rd32(io+REG_BLDCNT)==(i ? 0x100d0844u : 0x100d1e44u)) ||
             (!i && bw_rd32(io+12)==0x1c1b1d12) || bw_rd32(io+12)==0x1d0b1e12) &&
            (bw_rd32(io)&0x800))
            j.selector|=1u<<i;
        if (i && bw_rd32(io)==0x00011710u && bw_rd32(io+REG_BLDCNT)==0x10070442u)
            j.selector|=1u<<i;
        if (!native_cache[i]) native_cache[i]=calloc(1,sizeof(NativeMenuCache));
        if (!native_cache[i]) return 0;
    }
    if (!gx_menu_buffers(j.p,j.selector,j.p[0].gx)) return 0;
    g2d_tables_init();
    g2d_par_run(2,menu_job,&j);
    if (j.ok[0] && j.ok[1] && ctr_menu_submit(j.p,upper,used)) return 1;
    /* A failed pair can leave dirty texture data that was never flushed. */
    for (unsigned i=0;i<2;++i) native_cache[i]->valid=native_cache[i]->mask_valid=0;
    return 0;
}
