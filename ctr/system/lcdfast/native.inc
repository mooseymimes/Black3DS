/* LCD-only path. Never publish this cache to DS capture/feedback, either
 * stereo eye, or a software screen requested by a diagnostic tool. */
#include "present/gx/menu.h"

enum { MENU_ALL=(1u<<24)-1 };
/* What a frame has to rebuild. A glowing button only changes colours, so
 * neither the layers nor the sprites need to be read again. */
enum { MENU_COLORS=1, MENU_OBJS=2, MENU_BGS=4, MENU_REDO=7 };
extern int ctr_weather_active(void);
typedef struct {
    CtrTextPlane plane[4];
    unsigned valid, control, alpha, dual, objects, call;
    unsigned char index[SCREEN_PX], priority[SCREEN_PX], semi[SCREEN_PX];
    u16 colors[512];
    /* One column mask per visible palette entry in each tile row.
     * Keep opaque foreground sprites independent of both DS blends. */
    u32 palette_tiles[24][512], front[24], mixed[24], front_palette[256];
    unsigned split, rgba[512], raw[512], mix[2][512];
    unsigned mix_key[2], mix_valid;
    u16 rear[2];
    unsigned mask_valid, window_mask, rolling, catalog;
    struct { unsigned order[4],rank[4],count,rear; } stack; /* of the last build */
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
        if ((s->colors[k]&32767)!=(bw_rd16(e->bg_pal_raw+2*k)&32767) && s->used[k]) same=0;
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
                if (s->call) p->mask[y*256+x]=v;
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
    unsigned *colors, *raw, (*mix)[512];
    const u8 *plane[4];
    unsigned order[4],rank[4],count,blend,eva,evb,windows[2],rear,catalog;
} NativeMenuPalette;

/* Choose the two frontmost nonzero samples, with OBJ ahead on ties.
 * Rank also preserves the BG number tie-break. The GPU inserts opaque
 * GX at priority zero between this layer and the front sprite batch. */
static inline unsigned menu_sample(const NativeMenuPalette *m,NativeMenuCache *s,
                                   unsigned at,unsigned obj,unsigned rear,unsigned variant,
                                   unsigned mask,u32 *usage,u32 tile)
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
    usage[a]|=tile;
    if ((mask&32) && ((m->blend>>8)&(1u<<second)) &&
        ((first==4 && s->semi[at]) || ((m->blend&64) && (m->blend&(1u<<first))))) {
        if (m->catalog && second==3) return (a+1)<<8;
        usage[b]|=tile;
        if (second==m->rear) return m->mix[variant][a];
        return menu_mix(m->raw[a],m->raw[b],m->eva,m->evb);
    }
    return m->colors[a];
}

/* Summary pixelates selected foreground planes as it turns a page.
 * Use screen-space anchors after tile flips and scroll, before priority
 * and blending. Each source anchor survives its own expansion. The
 * plane is decoded again on the first unmosaiced draw. */
static void menu_mosaic(CtrTextPlane *c,unsigned grid)
{
    unsigned w=(grid&15)+1,h=(grid>>4)+1;
    for (unsigned y=0;y<192;y+=h) {
        u8 *line=c->index+y*256;
        if (w!=1) for (unsigned x=0;x<256;x+=w) {
            unsigned end=x+w<256 ? x+w : 256;
            for (unsigned j=x+1;j<end;++j) line[j]=line[x];
        }
        for (unsigned j=1;j<h && y+j<192;++j) memcpy(line+j*256,line,256);
    }
    c->valid=0;
    c->dirty=MENU_ALL;
    memset(c->columns,0xff,sizeof c->columns);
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

/* The input snapshot names what changed since the last build. Layers and
 * sprites that did not change keep their resolved indices. */
static int menu_prepare(Engine *e,NativeMenuCache *s,MenuLayers *p,unsigned selector,unsigned what)
{
    NativeMenuPalette m={.colors=s->rgba,.raw=s->raw,.mix=s->mix};
    const unsigned dc=e->dispcnt,alpha=reg32(e,REG_BLDCNT);
    unsigned rebuild=0;
    int window=(dc&0x8000)!=0;
    if (e->unsup || e->obj_rgb || e->obj_ext_colors || e->n_rasters || e->n_abgs ||
        (e->layer3d.enabled && (e->layer3d.priority || e->layer3d.hofs))) return 0;
    m.blend=alpha&65535;
    m.eva=(alpha>>16)&31; if (m.eva>16) m.eva=16;
    m.evb=(alpha>>24)&31; if (m.evb>16) m.evb=16;
    m.windows[0]=window ? reg16(e,REG_WINOUT)&63 : 63;
    m.windows[1]=(reg16(e,REG_WINOUT)>>8)&63;
    unsigned key=dc&0x00ffffffu;
    m.rear=6;
    if (!e->main && dc==0x00219f10u && reg32(e,12)==0x1c1b1d12 &&
        alpha==0x0a060844 && !e->bgs[3].vofs) {
        if (!s->samples) s->samples=malloc(SCREEN_PX*sizeof(*s->samples));
        m.catalog=s->samples!=NULL;
    }
    unsigned scroll=(dc&0x800) ? 3 : 2;
    const int opaque=!window && !m.blend && e->bgs[scroll].priority==3;

    if (!(what&MENU_BGS)) {
        memcpy(m.order,s->stack.order,sizeof m.order);
        memcpy(m.rank,s->stack.rank,sizeof m.rank);
        m.count=s->stack.count;
        m.rear=s->stack.rear;
        key=s->control;
        p->dual=s->dual;
        p->rolling=s->rolling;
        if (p->dual || p->rolling) {
            unsigned n=s->mask_valid&3;
            p->scroll_x=e->io[16+4*n];
            p->scroll_y=e->io[18+4*n];
        }
        for (unsigned j=0;j<m.count;++j) {
            unsigned n=m.order[j];
            if (n!=m.rear && !(m.catalog && n==3)) m.plane[n]=s->plane[n].index;
        }
    } else for (unsigned n=0;n<4;++n) {
        const G2dBgLayer *bg=e->bgs+n;
        if (!bg->enabled) continue;
        if (!bg->nscr || bg->nscr->count>4096 || !bg->ncgr ||
            bg->ncgr->bytes_per_tile!=32 || bg->ncgr->tile_data_size<32768) return 0;
        if (n==scroll && selector && menu_selector(s,p,bg,n,e,opaque)) {
            if (p->mask_dirty) rebuild=1;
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
        if ((e->mosaic_bgs&(1u<<n)) && e->io[REG_MOSAIC])
            menu_mosaic(c,e->io[REG_MOSAIC]);
        for (unsigned rows=c->dirty&MENU_ALL;rows;rows&=rows-1) {
            unsigned row=__builtin_ctz(rows);
            p->tiles[row]|=c->columns[row];
        }
        c->dirty=0;
    }
    memcpy(s->stack.order,m.order,sizeof m.order);
    memcpy(s->stack.rank,m.rank,sizeof m.rank);
    s->stack.count=m.count;
    s->stack.rear=m.rear;
    const int split=p->sprites!=NULL;
    rebuild|=!s->valid || s->control!=key || s->alpha!=alpha || s->dual!=p->dual ||
             s->rolling!=p->rolling || s->catalog!=m.catalog || s->split!=(unsigned)split ||
             (window && s->window_mask!=reg16(e,REG_WINOUT));
    s->split=split;
    s->rolling=p->rolling;
    s->catalog=m.catalog;
    s->window_mask=reg16(e,REG_WINOUT);
    s->valid=0;
    s->control=key; s->alpha=alpha; s->dual=p->dual;
    if (rebuild) {
        memset(p->tiles,0xff,sizeof p->tiles);
        memset(s->front_palette,0,sizeof s->front_palette);
        memset(s->front,0,sizeof s->front);
        memset(s->mixed,0,sizeof s->mixed);
        s->objects=0;
        s->mix_valid=0;
    }
    unsigned changed[16]={0};
    for (unsigned i=0;i<512;++i) {
        unsigned v=bw_rd16(e->bg_pal_raw+2*i)&32767;
        if (!rebuild && s->colors[i]==v) continue;
        changed[i>>5]|=1u<<(i&31);
        s->colors[i]=v;
        m.raw[i]=(v&31)|((v&992)<<5)|((v&31744)<<10);
        m.colors[i]=menu_rgba(v);
        if (!rebuild) {
            for (unsigned row=0;row<24;++row) p->tiles[row]|=s->palette_tiles[row][i];
            if (split && i>=256) {
                for (unsigned rows=s->front_palette[i-256];rows;rows&=rows-1) {
                    unsigned row=__builtin_ctz(rows);
                    p->obj_tiles[row]|=s->front[row];
                }
                s->front_palette[i-256]=0;
            }
        }
    }
    if (p->rolling) m.colors[0]=0;
    if (p->dual) {
        /* On selector-only scrolls the two exact DS colour tables stay
         * resident. A cycling palette dirties only affected products. */
        for (unsigned k=0;k<2;k++) {
            unsigned b=s->rear[k], stamp=s->colors[b]|(m.eva<<16)|(m.evb<<21);
            if (!s->mix_valid || s->mix_key[k]!=stamp) {
                for (unsigned i=0;i<512;i++)
                    m.mix[k][i]=menu_mix(m.raw[i],m.raw[b],m.eva,m.evb);
                s->mix_key[k]=stamp;
            } else for (unsigned j=0;j<16;++j) {
                for (unsigned edits=changed[j];edits;edits&=edits-1) {
                    unsigned i=32*j+__builtin_ctz(edits);
                    m.mix[k][i]=menu_mix(m.raw[i],m.raw[b],m.eva,m.evb);
                }
            }
        }
        s->mix_valid=1;
    } else s->mix_valid=0;
    const u8 *src[]={e->obj_index,e->obj_prio,e->obj_semi,e->objwin};
    u8 *dst[]={s->index,s->priority,s->semi,s->window};
    for (unsigned row=0;row<24;++row) {
        unsigned bit=1u<<row,off=row*2048,edits=rebuild ? ~0u : 0;
        if (what&MENU_OBJS) for (unsigned n=0;n<3u+window;++n) {
            const u8 *from=src[n]+off;
            u8 *to=dst[n]+off;
            if (!rebuild && !memcmp(to,from,2048)) continue;
            u32 tiles=~0u;
            if (!rebuild) {
                tiles=0;
                for (unsigned i=0;i<2048;i+=8)
                    if (memcmp(to+i,from+i,8)) tiles|=1u<<((i>>3)&31);
            }
            if (n==3) p->tiles[row]|=tiles;
            edits|=tiles;
            memcpy(to,from,2048);
        }
        if (!split) {
            p->tiles[row]|=edits;
            continue;
        }
        edits|=p->obj_tiles[row];
        if (!edits) continue;
        /* Capture the old footprint before replacing it. A priority
         * change can reveal a previously blended OBJ, or cover one. */
        const unsigned old_front=s->front[row], old_mixed=s->mixed[row];
        s->front[row]&=~edits;
        s->mixed[row]&=~edits;
        for (unsigned todo=edits;todo;todo&=todo-1) {
            unsigned col=__builtin_ctz(todo), tile=1u<<col;
            for (unsigned y=row*8;y<row*8+8;++y) for (unsigned x=8*col;x<8*col+8;++x) {
                unsigned at=y*256+x, obj=s->index[at], rgba=0;
                if (obj && (m.windows[window && s->window[at]]&16)) {
                    if (!s->priority[at] && !s->semi[at] && !(m.blend&16)) {
                        s->front_palette[obj]|=bit;
                        s->front[row]|=tile;
                        rgba=m.colors[256+obj];
                    } else {
                        if (!s->priority[at] && p->gx) return 0;
                        s->mixed[row]|=tile;
                    }
                }
                p->sprites[menu_offset(x,y)]=rgba;
            }
        }
        p->tiles[row]|=edits&(old_mixed|s->mixed[row]);
        if (s->front[row]) s->objects|=bit;
        else s->objects&=~bit;
        p->obj_tiles[row]=rebuild ? ~0u : edits&(old_front|s->front[row]);
        if (p->obj_tiles[row]) p->obj_bands|=bit;
    }
    /* Two Summary outputs differ only at the scrolling backdrop.
     * Resolve non-OBJ pixels once for both textures, including BD when
     * the selector is transparent. Other priority stacks use menu_sample. */
    const int summary=p->dual && !window && m.rear==3 &&
        (m.blend==0x1e44 || m.blend==0x0844) &&
        m.plane[1] && m.plane[2] && m.rank[1]==10 && m.rank[2]==19 &&
        m.rank[3]==28 && (!m.plane[0] || m.rank[0]==1);
    for (unsigned row=0;row<24;++row) {
        u32 dirty=p->tiles[row];
        if (!dirty) continue;
        p->bands|=1u<<row;
        u32 *usage=s->palette_tiles[row];
        if (dirty==~0u) memset(usage,0,512*sizeof *usage);
        else for (unsigned i=0;i<512;++i) usage[i]&=~dirty;
        for (;dirty;dirty&=dirty-1) {
          unsigned col=__builtin_ctz(dirty),tile=1u<<col;
          for (unsigned y=row*8;y<row*8+8;++y) for (unsigned x=8*col;x<8*col+8;++x) {
            unsigned at=256*y+x, off=menu_offset(x,y);
            unsigned obj=s->index[at],mask=m.windows[window && s->window[at]];
            if (split && (p->sprites[off]&255)) obj=0;
            if (summary && !obj) {
                unsigned fg=m.plane[0] ? m.plane[0][at] : 0;
                if (!fg) fg=m.plane[1][at];
                if (fg) {
                    usage[fg]|=tile;
                    p->base[0][off]=p->base[1][off]=m.colors[fg];
                } else {
                    unsigned a=m.plane[2][at];
                    if (a) usage[a]|=tile;
                    for (unsigned k=0;k<2;++k) {
                        unsigned b=s->rear[k];
                        if (b || !a) usage[b]|=tile;
                        p->base[k][off]=!a ? m.colors[b] : b ? m.mix[k][a] : m.colors[a];
                    }
                }
                continue;
            }
            if (m.catalog) s->samples[at]=menu_sample(&m,s,at,obj,1,0,mask,usage,tile);
            else p->base[0][off]=menu_sample(&m,s,at,obj,s->rear[0],0,mask,usage,tile);
            if (p->dual) p->base[1][off]=menu_sample(&m,s,at,obj,s->rear[1],1,mask,usage,tile);
          }
        }
    }
    p->objects=!!s->objects;
    if (m.catalog) {
        menu_catalog(&m,s,p,reg16(e,REG_BG0HOFS+12),p->bands);
        memset(p->tiles,0xff,sizeof p->tiles);
    }
    p->sprite_only=!!p->obj_bands && !p->bands;
    s->valid=1;
    return 1;
}

/* Text-only engines. Exclude capture, affine, colour windows other than
 * the known Pokedex OBJ window, and forced blank. Master brightness
 * is applied to the completed LCD pass, after GX and sprites. */
static int menu_supported(const u8 *io,unsigned main)
{
    unsigned dc=bw_rd32(io),blend=bw_rd16(io+REG_BLDCNT);
    if ((dc&0xc0037097u)!=0x00011010u || (blend&0x80) ||
        ((dc&0x8000) && (main || dc!=0x00219f10u)) ||
        ((dc&8) && (!main || (bw_rd16(io+8)&3) || (bw_rd16(io+16)&511)))) return 0;
    for (unsigned i=0;i<4;++i) {
        if (!(dc&(256u<<i))) continue;
        unsigned cnt=bw_rd16(io+8+2*i);
        if (cnt&128) return 0;
        /* Only ordinary text planes can be expanded in the index
         * cache. Keep GX and the scrolling selector on their old path. */
        if (io[REG_MOSAIC] && (cnt&64) &&
            ((!i && (dc&8)) || i==((dc&0x800) ? 3u : 2u))) return 0;
    }
    return 1;
}

#ifndef MENU_BUILD
#define MENU_BUILD(what) ((void)0)   /* the test counts them */
#endif

typedef struct {
    const G2dHwState *hw;
    MenuLayers p[2];
    unsigned selector;
    int ok[2];
} NativeMenuJobs;

#include "system/lcdfast/menu_inputs.inc"
#include "system/lcdfast/call.inc"

/* The colours of a scrolling plane are part of its texture. */
static int menu_colors_kept(const G2dHwState *hw,const NativeMenuCache *s,unsigned i)
{
    const u8 *pal=hw->pal+i*1024;
    if (s->rolling) for (unsigned k=0;k<256;++k)
        if (s->used[k] && (s->colors[k]&32767)!=(bw_rd16(pal+2*k)&32767)) return 0;
    return 1;
}

/* A sprite can turn into one of the player's by its colours alone. */
static int menu_player_colors(const G2dHwState *hw,const NativeMenuCache *s,unsigned i)
{
    if (!avatar_palette_is_player) return 0;
    const u8 *pal=hw->pal+i*1024+512;
    for (unsigned k=0;k<16;++k) {
        u16 row[16];
        unsigned edited=0;
        for (unsigned j=0;j<16;++j) {
            row[j]=bw_rd16(pal+32*k+2*j);
            edited|=(row[j]^s->colors[256+16*k+j])&32767;
        }
        if (edited && avatar_palette_is_player(row)) return 1;
    }
    return 0;
}

static void menu_job(void *arg,unsigned i)
{
    NativeMenuJobs *j=arg;
    NativeMenuCache *s=native_cache[i];
    MenuLayers *p=j->p+i;
    const u8 *io=j->hw->io+(i ? REG_SUB_BASE : 0);
    int call=!i && call_layout(io);
    if (call || s->call) {
        if (menu_inputs[i]) menu_inputs[i]->valid=0;
        if (!call) {
            s->call=s->valid=s->mask_valid=s->rolling=s->dual=0;
            for (unsigned n=0;n<4;n++) s->plane[n].valid=0;
        }
    }
    unsigned rear=(s->rolling || s->dual) ? (s->mask_valid&3) : 0;
    unsigned what=call ? MENU_REDO : menu_changes(j->hw,i,rear);
    if (!s->valid || s->split!=(p->sprites!=NULL)) what=MENU_REDO;
    if ((what&MENU_COLORS) && !menu_colors_kept(j->hw,s,i)) what|=MENU_BGS;
    if ((what&MENU_COLORS) && !(what&MENU_OBJS) && menu_player_colors(j->hw,s,i)) what|=MENU_OBJS;
    if (what && !i && ctr_weather_active()) what=MENU_REDO;
    MENU_BUILD(what);
    if (!what) {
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
    if (what==MENU_COLORS) {
        e->bg_pal_raw=e->hw->pal+i*1024;
        j->ok[i]=menu_prepare(e,s,p,(j->selector>>i)&1,what);
        free(e);
        return;
    }
    /* Gather only the video memory that is read below. */
    const u32 dc=e->dispcnt;
    if (!(what&MENU_BGS)) e->dispcnt&=~0xf00u;
    if (!(what&MENU_OBJS)) e->dispcnt&=~0x1000u;
    int ready=!alloc_engine(e);
    e->dispcnt=dc;
    /* build_bgs only records the GX pointer. The data stays in fx.world. */
    if (ready && (!(what&MENU_BGS) || (call ?
        (!build_text(e,0,reg16(e,8)) && !build_text(e,1,reg16(e,10))) :
        !build_bgs(e,j->p[i].gx ? e->io : NULL)))) {
        /* Pooled software engines leave the metadata of transparent
         * pixels untouched. Keep it deterministic for dirty comparisons. */
        if (what&MENU_OBJS) {
            memset(e->obj_prio,0,SCREEN_PX);
            memset(e->obj_semi,0,SCREEN_PX);
        }
        if (!(what&MENU_OBJS) || !build_objs(e))
            j->ok[i]=call ? call_prepare(e,s,p) : menu_prepare(e,s,p,(j->selector>>i)&1,what);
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
        j.p[i].master=mb;
        if ((mb&31)==16 && (bw_rd32(io)&0x30080u)==0x10000u)
            j.p[i].fill=(mb>>14)==1 ? 0xffffffffu : 0xff000000u;
    }
    if (j.p[0].fill && j.p[1].fill) return ctr_menu_submit(j.p,upper,0);
    if (call_layout(hw.io)) j.selector=1;
    else if (!menu_supported(hw.io,1)) return 0;
    if (!menu_supported(hw.io+REG_SUB_BASE,0)) return 0;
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
    if (!gx_menu_buffers(j.p,j.selector,3)) return 0;
    g2d_tables_init();
    g2d_par_run(2,menu_job,&j);
    if (j.ok[0] && j.ok[1] && ctr_menu_submit(j.p,upper,used)) return 1;
    /* A failed pair can leave dirty texture data that was never flushed. */
    for (unsigned i=0;i<2;++i) native_cache[i]->valid=native_cache[i]->mask_valid=0;
    return 0;
}
