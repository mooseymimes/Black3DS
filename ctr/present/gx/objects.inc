/* Battle sprites share the regular overlay texture. Only native DS
 * sampling is exact here. The filtered 400-wide path still combines
 * overlapping sprites before sampling the composed image. */
static struct {
    PicaVertex *vertices;
    C3D_BufInfo buffers;
    PicaObj old[128];
    u8 slot[128];
    u16 colors[256],banks[128];
    unsigned count,split,planes;
    int valid,failed;
} sprint;

unsigned ctr_sprint_obj_count(void)
{
    unsigned n=sprint.planes;
    sprint.planes=0;
    return n;
}

static void sprint_close(void)
{
    linearFree(sprint.vertices);
    sprint.vertices=NULL;
}

int pica_sprint_ready(void)
{
    if (ctr_native_res || sprint.failed) return 0;
    if (sprint.vertices) return 1;
    sprint.failed=1;
    PicaVertex *v=linearAlloc(128*6*sizeof(*v));
    if (!v) return 0;
    BufInfo_Init(&sprint.buffers);
    if (BufInfo_Add(&sprint.buffers,v,sizeof(*v),3,0x210)<0 || atexit(sprint_close)) {
        linearFree(v);
        return 0;
    }
    sprint.vertices=v;
    sprint.failed=0;
    return 1;
}

/* Clip in DS coordinates before the viewport transform. A source can
 * wrap the 512x256 coordinate space onto the left or top edge. UVs
 * follow the original, unclipped rectangle, including both flips. */
static void sprint_quad(PicaVertex *v,const PicaObj *o)
{
    int x=o->b&511,y=o->a&255;
    if (x>=256) x-=512;
    if (y>=192) y-=256;
    int x0=x<0 ? 0 : x, x1=x+o->w>256 ? 256 : x+o->w;
    int y0=y<0 ? 0 : y, y1=y+o->h>192 ? 192 : y+o->h;
    static const u8 ix[6]={0,1,2,0,2,3};
    for (unsigned i=0;i<6;++i) {
        int sx=ix[i]==1 || ix[i]==2 ? x1 : x0;
        int sy=ix[i]<2 ? y1 : y0;
        int tx=o->tx+((o->b&0x1000) ? o->w-(sx-x) : sx-x);
        int ty=o->ty+((o->b&0x2000) ? o->h-(sy-y) : sy-y);
        v[i]=(PicaVertex){sx*(1.f/128)-1,1-sy*(1.f/96),-.5f,1,
                          tx*(1.f/256),1-ty*(1.f/256),0,255,255,255,31};
    }
}

/* Keep the unmodified tile bytes, not a rasterized DS screen. Each
 * range is bounded by the planner. A missing OBJ page reads as zero. */
static int sprint_source(const PicaObjBatch *q,u8 *old,unsigned off,unsigned n,int dirty)
{
    static const u8 zero[4096];
    while (n) {
        unsigned in=off&16383,len=16384-in;
        if (len>n) len=n;
        const u8 *page=q->pages[off>>14];
        const u8 *src=page ? page+in : zero;
        if (dirty || memcmp(old,src,len)) {
            memcpy(old,src,len);
            dirty=1;
        }
        off+=len;
        old+=len;
        n-=len;
    }
    return dirty;
}

/* The source tile and palette can change without moving the quad. Compare
 * the attributes that sprint_quad consumes and its destination slot. A
 * priority change may move other quads even if their OAM is unchanged. */
static void sprint_vertices(const PicaObjBatch *q)
{
    unsigned n=0,first=q->n,end=0;
    /* Back to front, with lower OAM indices drawn last on ties. */
    for (int p=1;p>=0;--p) {
        for (unsigned i=q->n;i;) {
            const PicaObj *o=&q->item[--i],*prev=sprint.old+i;
            if (((o->c>>10)&1)!=p) continue;
            if (!sprint.valid || i>=sprint.count || sprint.slot[i]!=n ||
                ((o->a^prev->a)&255) || ((o->b^prev->b)&0x31ff) ||
                o->tx!=prev->tx || o->ty!=prev->ty || o->w!=prev->w || o->h!=prev->h) {
                if (!end) first=n;
                end=n+1;
                sprint_quad(sprint.vertices+n*6,o);
                sprint.slot[i]=n;
            }
            ++n;
        }
        if (p) sprint.split=n*6;
    }
    if (end) GSPGPU_FlushDataCache(sprint.vertices+first*6,(end-first)*6*sizeof(PicaVertex));
}

static void sprint_upload(const PicaObjBatch *q,const u8 *pal)
{
    int rebuild=!sprint.valid;
    int changed=rebuild || sprint.count!=q->n || memcmp(sprint.old,q->item,q->n*sizeof(PicaObj));
    if (changed) sprint_vertices(q);
    /* Index zero is transparent in each 4-bit bank, but only once across
     * the entire 8-bit palette. Cache the converted colors between draws. */
    unsigned changed4=0,changed8=0;
    if (rebuild || memcmp(combat.palette,pal,512)) {
        for (unsigned j=1;j<256;++j) {
            u16 color=pica_5551(pal[2*j]|pal[2*j+1]<<8);
            if (sprint.colors[j]==color) continue;
            sprint.colors[j]=color;
            changed8|=1u<<(j>>4);
            if (j&15) changed4|=1u<<(j>>4);
        }
        memcpy(combat.palette,pal,512);
    }
    u16 *dst=combat.sprites.tex.data;
    unsigned first=256*256,end=0;
    u8 *raw=combat.objects;
    for (unsigned i=0;i<q->n;++i) {
        const PicaObj *o=q->item+i,*prev=sprint.old+i;
        unsigned deep=o->a&0x2000, bytes=(o->w*o->h)>>!deep;
        int moved=o->tx!=prev->tx || o->ty!=prev->ty || o->w!=prev->w || o->h!=prev->h;
        /* A size or format change shifts the raw snapshot of following
         * sprites even when they still fit in their previous atlas row. */
        if (i>=sprint.count || moved || ((o->a^prev->a)&0x2000)) rebuild=1;
        int dirty=rebuild || (deep ? (changed8&sprint.banks[i]) :
                   ((o->c^prev->c)&0xf000) || (changed4&(1u<<(o->c>>12))));
        u8 *src=raw;
        raw+=bytes;
        if (!sprint_source(q,src,(o->c&1023)*64,bytes,dirty)) continue;
        /* Flush the range of Morton tiles touched, including any gap
         * between them, with one cache operation per batch. */
        unsigned start=tile_offset(o->tx,o->ty);
        unsigned stop=start+(o->h-8)*256+o->w*8;
        if (first>start) first=start;
        if (end<stop) end=stop;
        u16 row[16];
        unsigned banks=0;
        if (!deep) {
            memcpy(row,sprint.colors+16*(o->c>>12),sizeof row);
            row[0]=0;
        }
        for (unsigned y=0;y<o->h;y+=8) for (unsigned x=0;x<o->w;x+=8) {
            u16 *tile=dst+tile_offset(o->tx+x,o->ty+y);
            if (deep) {
                for (unsigned k=0;k<64;++k) {
                    banks|=1u<<(src[k]>>4);
                    tile[tile_offset(k&7,k>>3)]=sprint.colors[src[k]];
                }
                src+=64;
            } else {
                tile_decode(tile,src,row,0);
                src+=32;
            }
        }
        if (deep) sprint.banks[i]=banks;
    }
    if (end) GSPGPU_FlushDataCache(dst+first,(end-first)*sizeof(*dst));
    if (changed) memcpy(sprint.old,q->item,q->n*sizeof(PicaObj));
    sprint.count=q->n;
    sprint.valid=1;
}

static void sprint_draw(int back)
{
    unsigned first=back ? 0 : sprint.split;
    unsigned n=back ? sprint.split : sprint.count*6-first;
    if (!n) return;
    C3D_BufInfo old=*C3D_GetBufInfo();
    C3D_SetBufInfo(&sprint.buffers);
    C3D_TexBind(0,&combat.sprites.tex);
    C3D_DrawArrays(GPU_TRIANGLES,first,n);
    C3D_SetBufInfo(&old);
}
