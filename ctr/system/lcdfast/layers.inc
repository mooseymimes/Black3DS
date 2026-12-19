/* The main engine frequently puts the 3D picture between two text planes.
 * Retain palette indices, not colours. Map and tile data may be modified
 * by ordinary writes, so validate the bytes as well as the scroll state. */
typedef struct {
    u16 map[4096];
    u8 tiles[1024*32], index[SCREEN_PX];
    u32 size;
    s32 x, y;
    int valid;
} CtrTextPlane;

static const u8 *ctr_plane_indices(CtrTextPlane *cache, const G2dBgLayer *bg)
{
    const G2dNscr *map=bg->nscr;
    const u8 *tiles=bg->ncgr->tile_data;
    const u32 bytes=map->count*sizeof(u16);
    if (cache->valid && cache->size==bg->screen_size &&
        cache->x==bg->hofs && cache->y==bg->vofs &&
        !memcmp(cache->map,map->entries,bytes) &&
        !memcmp(cache->tiles,tiles,sizeof cache->tiles))
        return cache->index;
    cache->size=bg->screen_size;
    cache->x=bg->hofs;
    cache->y=bg->vofs;
    memcpy(cache->map,map->entries,bytes);
    memcpy(cache->tiles,tiles,sizeof cache->tiles);
    for (unsigned y=0;y<SCREEN_H;++y) {
        u16 row[SCREEN_W];
        u8 *dst=cache->index+y*SCREEN_W;
        if (g2d_bg_row(bg,y,SCREEN_W,row)) {
            /* Row indices are one-based. 4bpp colour zero is transparent
             * in every palette bank, leaving index 0 for the backdrop. */
            for (unsigned x=0;x<SCREEN_W;++x) dst[x]=row[x] ? row[x]-1 : 0;
        } else memset(dst,0,SCREEN_W);
    }
    cache->valid=1;
    return cache->index;
}

static u32 ctr_plane_blend(u32 fg,u32 bg)
{
    u32 a=((fg>>24)*31u+127u)/255u;
    if (a==31u) return fg | 0xff000000u;
    u8 six[3];
    g2d_blend_3d((const u8 *)&fg,(const u8 *)&bg,a ? a : 1,six);
    return 0xff000000u | g2d_c6to8(six[0]) | ((u32)g2d_c6to8(six[1])<<8) |
           ((u32)g2d_c6to8(six[2])<<16);
}

/* The sub engine and the optional parallel behind-3D pass never touch
 * these two caches. The latter gets a NULL 3D input with BG0 enabled. */
static int ctr_text_mix(const Engine *e,const G2dFrameDesc *d,u8 *out)
{
    static CtrTextPlane planes[2];
    const G2dLayer3d *world=d->g3d;
    const G2dBlend *blend=d->blend;
    const G2dBgLayer *front=NULL,*back=NULL;
    unsigned lower=0,visible=0;
    if (!e->main || e->scale!=1 || e->exp_slot>=0 || e->need6 || d->out6 || d->zero6 ||
        d->n_objs || d->n_rasters || d->n_abgs || (e->dispcnt&0xe000u) ||
        e->unsup || g_shared_main || (world && world->hofs)) return 0;
    if (!world && (e->dispcnt&0x108u)==0x108u) return 0;
    for (unsigned i=0;i<4;++i) {
        const G2dBgLayer *bg=d->bgs+i;
        if (!bg->enabled) continue;
        if (!bg->nscr || !bg->ncgr || bg->nscr->count>4096 ||
            bg->ncgr->bytes_per_tile!=32 || bg->ncgr->tile_data_size<32768) return 0;
        visible|=1u<<i;
        /* BG0 wins same-priority ties with every text layer. */
        if (world && bg->priority<world->priority) {
            if (front) return 0;
            front=bg;
        } else {
            if (back) return 0;
            back=bg;
            lower=1u<<i;
        }
    }
    if (!visible) return 0;
    const unsigned targets=blend->first & (visible | G2D_LAYER_BD);
    int adjust=0;
    if (world) {
        if (blend->effect!=G2D_BLEND_NONE &&
            (blend->effect!=G2D_BLEND_ALPHA || targets)) return 0;
    } else if (blend->effect==G2D_BLEND_ALPHA) {
        if (targets) return 0;
    } else if (blend->effect!=G2D_BLEND_NONE) {
        adjust=blend->effect;
    }

    u32 colors[256];
    for (unsigned i=0;i<256;++i) {
        const G2dColor c=e->bg_colors[i];
        u32 px=0xff000000u|c.r|((u32)c.g<<8)|((u32)c.b<<16);
        if (adjust && (targets & (i ? lower : G2D_LAYER_BD))) {
            const unsigned amount=blend->evy<16 ? blend->evy : 16;
            for (unsigned k=0;k<24;k+=8) {
                unsigned a=(((px>>k)&255)*31+127)/255;
                unsigned v=adjust==G2D_BLEND_BRIGHT_UP ?
                    a+(((31-a)*amount)>>4) : a-((a*amount)>>4);
                px=(px & ~(255u<<k)) | ((v*255/31)<<k);
            }
        }
        colors[i]=px;
    }
    const u8 *under=back ? ctr_plane_indices(planes,back) : NULL;
    const u8 *over=front ? ctr_plane_indices(planes+1,front) : NULL;
    if (!world) {
        for (unsigned i=0;i<SCREEN_PX;++i) memcpy(out+4*i,colors+under[i],4);
        return 1;
    }
    const unsigned second=blend->second;
    for (unsigned i=0;i<SCREEN_PX;++i) {
        u32 px;
        if (over && over[i]) px=colors[over[i]];
        else {
            memcpy(&px,world->rgba+4*i,4);
            if ((px>>24)!=255) {
                const unsigned index=under ? under[i] : 0;
                if (!(px>>24)) px=colors[index];
                else if (second & (index ? lower : G2D_LAYER_BD))
                    px=ctr_plane_blend(px,colors[index]);
                else px|=0xff000000u;
            }
        }
        memcpy(out+4*i,&px,4);
    }
    return 1;
}
