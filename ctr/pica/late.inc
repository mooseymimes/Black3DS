/* Keep a snapshot in the same linear allocation a displayed vertex needs.
 * GX can overwrite its lists and VRAM between a skipped swap and the next
 * display or capture. Delay float conversion and, for independent quads,
 * expansion into triangle indices until a real consumer arrives. */
#include <stddef.h>
#include "system/relay.h"
#if defined(__3DS__) || defined(CTR_RELAY_TEST)
#define CTR_QUAD_STREAM
static inline void ctr_quad_indices(u16 *dst,unsigned base,unsigned count)
{
    for (unsigned i=0;i<count;i+=4,dst+=6) {
        unsigned v=base+i;
        dst[0]=v; dst[1]=v+1; dst[2]=v+2;
        dst[3]=v; dst[4]=v+2; dst[5]=v+3;
    }
}
#endif
typedef struct { s32 x,y,z,w,s,t; u8 r,g,b,perspective; } CtrRawVertex;
#ifdef CTR_QUAD_STREAM
typedef struct CtrBattleSpan CtrBattleSpan;
typedef struct {
    G3dVertex src[4];
    unsigned epoch,base,index,flags;
    float du,dv,shift;
    int ready;
} CtrSpriteQuad;
#endif
_Static_assert(sizeof(CtrRawVertex)<=sizeof(PicaMonoVertex) &&
               offsetof(G3dVertex,ctr_perspective)-offsetof(G3dVertex,x)==27,
               "raw GX vertex layout");
typedef struct {
    PicaVertex *dest;
    float du,dv;
    unsigned count,alpha,stereo;
#ifdef CTR_QUAD_STREAM
    u16 *elements;
    unsigned base;
    CtrBattleSpan *retained;
#endif
    float shift;
#ifdef CTR_QUAD_STREAM
    CtrSpriteQuad *cell;
#endif
} CtrLateSpan;
static struct {
    CtrLateSpan spans[128];
    unsigned n,total;
    int active;
} ctr_late;

#ifdef CTR_QUAD_STREAM
#include "pica/battle_vertices.inc"
#endif

static void ctr_late_clear(void)
{
    if (ctr_collect) ctr_late_dropped+=ctr_late.total;
    ctr_late.n=ctr_late.total=0;
    ctr_late.active=0;
}

static int ctr_late_copy(PicaVertex *out,const G3dVertex *v,const u16 *order,
                         unsigned count,float du,float dv,unsigned alpha,int stereo)
{
    if (ctr_late.n>=sizeof(ctr_late.spans)/sizeof(*ctr_late.spans)) return 0;
    ctr_late.spans[ctr_late.n++]=(CtrLateSpan){.dest=out,.du=du,.dv=dv,
        .count=count,.alpha=alpha,.stereo=stereo};
    ctr_late.total+=count;
    if (ctr_collect) ctr_late_queued+=count;
    for (unsigned i=0;i<count;++i)
        memcpy(pica_at(out,i),(const u8 *)&v[order[i]]+offsetof(G3dVertex,x),sizeof(CtrRawVertex));
    return 1;
}

static void ctr_late_finish(void)
{
    for (unsigned j=0;j<ctr_late.n;++j) {
        const CtrLateSpan *s=ctr_late.spans+j;
#ifdef CTR_QUAD_STREAM
        if (s->elements) {
            ctr_quad_indices(s->elements,s->base,s->count);
            if (ctr_collect) ctr_quad_done+=s->count/4;
        }
#endif
        PicaVertex *out=s->dest;
        for (unsigned i=0;i<s->count;++i) {
            CtrRawVertex v;
#ifdef CTR_QUAD_STREAM
            if (s->retained) v=ctr_battle_vertices.point[s->retained->base+i];
            else if (s->cell) {
                const unsigned flip=(s->cell->flags>>8)&1;
                const G3dVertex *src=s->cell->src+(i^((i&2) ? flip : 0));
                memcpy(&v,&src->x,sizeof v);
            }
            else
#endif
                memcpy(&v,pica_at(out,i),sizeof v);
            pica_store(out,i,(PicaVertex){v.x*(1.f/4096),v.y*(1.f/4096),
                             ((float)v.z-(float)v.w)*(1.f/8192),v.w*(1.f/4096),
                             v.s*s->du,1.f-v.t*s->dv,
                             s->shift ? s->shift*(v.w*(1.f/4096)) :
                             s->stereo && v.perspective==1 && v.w>0 ? 1.f : 0.f,
                             v.r,v.g,v.b,s->alpha});
        }
#ifdef CTR_QUAD_STREAM
        if (s->retained) s->retained->ready=1;
        if (s->cell) s->cell->ready=1;
#endif
    }
    if (ctr_collect) ctr_late_done+=ctr_late.total;
    ctr_late.n=ctr_late.total=0;
    ctr_late.active=0;
}
