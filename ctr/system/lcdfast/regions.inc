/* Reuse the Continue cache for the main screen while it is showing a
 * party, summary or opaque text menu. A capture can change the caller's
 * RGBA buffer at any time, so keep our own pre-brightness pixels. */
enum { CTR_MENU_LINES=8, CTR_MENU_PX=SCREEN_W*CTR_MENU_LINES,
       CTR_MENU_BANDS=SCREEN_H/CTR_MENU_LINES };
typedef struct {
    unsigned changed;
    const u8 *gx;
    u8 *dst;
    unsigned next;
} CtrMenuRegions;

/* An alpha byte of zero means the underlying text and OBJ alone decide
 * the sample. Revisit both the current and previous footprints to erase
 * moving models, even if their RGB data outside the model is nonzero. */
static unsigned ctr_gx_spans(const u8 *gx)
{
    unsigned mask=0;
    for (unsigned chunk=0;chunk<8;++chunk) {
        u32 any=0;
        for (unsigned i=0;i<32;i+=4,gx+=16) {
            u32 v[4];
            memcpy(v,gx,sizeof v);
            any|=v[0]|v[1]|v[2]|v[3];
        }
        if (any>>24) mask|=1u<<chunk;
    }
    return mask;
}

static u8 ctr_menu_gx[SCREEN_H];
static void ctr_menu_begin(CtrMenuRegions *m,const Engine *e,u8 *out,
                           const u32 *colors,unsigned active,int layout,const u8 *gx)
{
    static u32 previous[512];
    static unsigned previous_layers;
    unsigned key=active, dirty=0;
    for (unsigned n=0;n<4;++n) {
        if (!(active&(1u<<n))) continue;
        key|=e->bgs[n].priority<<(4+2*n);
        dirty|=ctr_planes[n].dirty;
        ctr_planes[n].dirty=0;
    }
    m->gx=gx;
    m->next=0;
    m->dst=out;
    m->changed=~0u;
    PrismMenu *s=prism_buffer();
    if (!s) return;
    if (s->valid!=layout || key!=previous_layers ||
        memcmp(colors,previous,sizeof previous)) {
        memcpy(previous,colors,sizeof previous);
        previous_layers=key;
        dirty=~0u;
    }
    s->valid=layout;
    /* These three source planes already contain the winning sprite.
     * Comparing them also covers tile, OAM, priority and palette-bank edits. */
    const u8 *src[]={e->obj_index,e->obj_prio,e->obj_semi};
    u8 *saved[]={s->bytes,s->bytes+SCREEN_PX,(u8 *)s->top};
    for (unsigned n=0;n<(layout==4 ? 3u : 2u);++n) {
        for (unsigned b=0;b<CTR_MENU_BANDS;++b) {
            unsigned off=b*CTR_MENU_PX;
            if ((dirty&(1u<<b)) || memcmp(saved[n]+off,src[n]+off,CTR_MENU_PX)) {
                dirty|=1u<<b;
                memcpy(saved[n]+off,src[n]+off,CTR_MENU_PX);
            }
        }
    }
    m->changed=dirty;
    m->dst=(u8 *)s->color;
}

static int ctr_menu_next(CtrMenuRegions *m,unsigned *lo,unsigned *hi)
{
    while (m->next<SCREEN_PX) {
        unsigned at=m->next, y=at/SCREEN_W, band=y/CTR_MENU_LINES;
        if (m->changed&(1u<<band)) {
            /* A full repaint has no GX history. Mark all chunks only
             * if there is a 3D source, for the next frame's first use. */
            memset(ctr_menu_gx+y,m->gx ? 255 : 0,CTR_MENU_LINES);
            *lo=at;
            *hi=m->next=at+CTR_MENU_PX;
            return 1;
        }
        if (!m->gx && !ctr_menu_gx[y]) {
            m->next+=SCREEN_W;
            continue;
        }
        unsigned now=m->gx ? ctr_gx_spans(m->gx+4*at) : 0;
        unsigned both=ctr_menu_gx[y]|now;
        ctr_menu_gx[y]=now;
        m->next+=SCREEN_W;
        if (!both) continue;
        *lo=at+32*__builtin_ctz(both);
        *hi=at+32*(32-__builtin_clz(both));
        return 1;
    }
    return 0;
}

static void ctr_menu_end(const CtrMenuRegions *m,u8 *out)
{
    if (m->dst!=out) memcpy(out,m->dst,SCREEN_PX*4);
    ++prism_menus;
}
