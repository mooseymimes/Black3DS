/* On a late field swap the next GX list can replace this one before
 * either eye is drawn. Keep the sorted face order, UV scale and live
 * materials, but postpone the per-corner remap, triangle expansion and
 * vertex conversion. A DS capture consumes the same snapshot as display.
 *
 * The software rasterizer's depth and under-color planes are idle from
 * successful PICA staging until resolve or the next swap. Both were
 * allocated at 320 x 192 for wide targets. Never borrow the color plane
 * or a pointer into the growable GX lists. */
enum { CTR_DEFER_VERTS=320*192*4/sizeof(G3dVertex), CTR_DEFER_RUNS=128, CTR_DEFER_BLOCK=64 };
typedef struct {
    unsigned base,count,alpha;
    float du,dv;
    u16 *faces;
} CtrDeferredRun;
typedef struct {
    u8 copy[(CTR_DEFER_VERTS+CTR_DEFER_BLOCK-1)/CTR_DEFER_BLOCK];
    u16 remap[CTR_DEFER_VERTS];
    CtrDeferredRun runs[CTR_DEFER_RUNS];
} CtrDeferredWork;
_Static_assert(sizeof(CtrDeferredWork)<=320*192*4 && CTR_DEFER_VERTS<=32768,
               "deferred field snapshot fits software planes and 15-bit indices");
static struct {
    CtrDeferredWork *work;
    G3dVertex *verts;
    PicaVertex *out;
    unsigned n,vertices,faces;
} ctr_defer;

static void ctr_defer_begin(const G3dTarget *t,const G3dGeom *g,PicaVertex *out,int eligible)
{
    if (ctr_collect) ctr_defer_dropped+=ctr_defer.faces;
    ctr_defer.n=ctr_defer.faces=0;
    ctr_defer.work=NULL;
    if (!eligible || t->width!=320 || t->height!=192 || !t->depth || !t->under ||
        g->n_verts>CTR_DEFER_VERTS || g->n_idx>PICA_CORNERS || g->n_polys<384) return;
    ctr_defer.work=(CtrDeferredWork *)(void *)t->under;
    ctr_defer.verts=(G3dVertex *)(void *)t->depth;
    ctr_defer.out=out;
    ctr_defer.vertices=g->n_verts;
    memset(ctr_defer.work->copy,0,sizeof ctr_defer.work->copy);
}

/* Reserve at most four output vertices per face, the same bound checked
 * by the resident mesh allocator. Only the referenced vertices will be
 * read. The source indices fit in the face's own 3 or 6 index slots.
 * Bit 15 tags quads until the final indices replace the source IDs. */
static unsigned ctr_defer_run(const G3dGeom *g,unsigned i,float du,float dv,
                              unsigned alpha,u16 *elements,unsigned *used,unsigned *end)
{
    const G3dPoly *p=g->polys+i;
    if (ctr_defer.n==CTR_DEFER_RUNS || g->n_polys-i<4 ||
        p[3].teximage!=p->teximage || p[3].attr!=p->attr) return 0;
    unsigned j=i,next=*end,reserve=*used;
    do {
        const G3dPoly *q=g->polys+j;
        if (q->teximage!=p->teximage || q->pltt_base!=p->pltt_base ||
            q->attr!=p->attr || q->count-3u>1u ||
            !g->verts[g->idx[q->first]].ctr_perspective) break;
        const u32 *src=g->idx+q->first;
        const unsigned a=src[0],b=src[1],c=src[2],d=q->count==4 ? src[3] : a;
        elements[next++]=a | ((q->count-3)<<15);
        elements[next++]=b;
        elements[next++]=c;
        if (q->count==4) {
            elements[next]=d;
            next+=3;
        }
        u8 *copy=ctr_defer.work->copy;
        copy[a/CTR_DEFER_BLOCK]=1;
        if (((a^b)|(a^c)|(a^d))>=CTR_DEFER_BLOCK) {
            copy[b/CTR_DEFER_BLOCK]=1;
            copy[c/CTR_DEFER_BLOCK]=1;
            copy[d/CTR_DEFER_BLOCK]=1;
        }
        reserve+=q->count;
    } while (++j<g->n_polys);
    if (j==i) return 0;
    ctr_defer.work->runs[ctr_defer.n++]=(CtrDeferredRun){*used,j-i,alpha,du,dv,elements+*end};
    ctr_defer.faces+=j-i;
    *used=reserve;
    *end=next;
    return j;
}

static void ctr_defer_seal(const G3dGeom *g)
{
    if (!ctr_defer.n) return;
    /* A few plants can be dynamic while a whole map stays on the GPU.
     * Snapshot only touched blocks, merging neighbors into one copy.
     * Wait for all material-specific position repairs before reading. */
    const u8 *copy=ctr_defer.work->copy;
    unsigned blocks=(g->n_verts+CTR_DEFER_BLOCK-1)/CTR_DEFER_BLOCK;
    for (unsigned i=0;i<blocks;) {
        if (!copy[i]) { ++i; continue; }
        const unsigned first=i*CTR_DEFER_BLOCK;
        do { ++i; } while (i<blocks && copy[i]);
        unsigned end=i==blocks ? g->n_verts : i*CTR_DEFER_BLOCK;
        memcpy(ctr_defer.verts+first,g->verts+first,(end-first)*sizeof(*g->verts));
    }
    if (ctr_collect) ctr_defer_queued+=ctr_defer.faces;
}

static void ctr_defer_finish(void)
{
    if (!ctr_defer.n) return;
    CtrDeferredWork *work=ctr_defer.work;
    memset(work->remap,0,ctr_defer.vertices*sizeof(u16));
    ctr_late.active=0;
    for (unsigned r=0;r<ctr_defer.n;++r) {
        const CtrDeferredRun *run=work->runs+r;
        u16 *dst=run->faces,order[256];
        unsigned used=run->base,count=0;
        for (unsigned j=0;j<run->count;++j) {
            unsigned tag=*dst;
            unsigned a=ctr_plain_corner(tag&32767,run->base,work->remap,order,&count,&used);
            unsigned b=ctr_plain_corner(dst[1],run->base,work->remap,order,&count,&used);
            unsigned c=ctr_plain_corner(dst[2],run->base,work->remap,order,&count,&used);
            *dst++=a; *dst++=b; *dst++=c;
            if (tag>>15) {
                unsigned d=ctr_plain_corner(*dst,run->base,work->remap,order,&count,&used);
                *dst++=a; *dst++=c; *dst++=d;
            }
            if (count>252 || j+1==run->count) {
                ctr_plain_vertices(ctr_defer.out+(used-count),ctr_defer.verts,order,count,
                                   run->du,run->dv,run->alpha,1);
                count=0;
            }
        }
    }
    if (ctr_collect) ctr_defer_done+=ctr_defer.faces;
    ctr_defer.n=ctr_defer.faces=0;
}
