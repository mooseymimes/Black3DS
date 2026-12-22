/* PICA can scale signed fixed-point positions and transform texel-space UVs
 * without six ARM11 integer-to-float conversions per vertex. Preserve Z-W
 * before the PICA's float24 arithmetic. An out-of-range lane rejects the
 * entire staged stream, before the GPU sees any of these records. */
typedef struct { u32 clip, tex; } CtrPackRange;

static inline void ctr_pack_point(PicaPacked *o, const G3dVertex *v,
                                  u32 color, unsigned stereo, CtrPackRange *range)
{
    const s32 x=v->x, y=v->y, w=v->w, z=(s32)((u32)v->z-(u32)w);
    range->clip|=(x+0x800000u)|(y+0x800000u)|(z+0x800000u)|(w+0x800000u);
    range->tex|=(v->s+0x8000u)|(v->t+0x8000u);
    /* Each coordinate can go directly into a single ARM word. Treat
     * the low 16 bits as a biased signed short for the PICA loader. */
    o->clip[0]=x^0x8000u; o->clip[1]=y^0x8000u;
    o->clip[2]=z^0x8000u; o->clip[3]=w^0x8000u;
    u32 uv=(u16)v->s|((u32)v->t<<16);
    memcpy(&o->s,&uv,sizeof uv);
    color|=stereo<<29;
    memcpy(&o->r,&color,sizeof color);
}

static void __attribute__((noinline)) ctr_compact_vertices(
    PicaPacked *restrict out, const G3dVertex *restrict vertices,
    const u16 *order, unsigned count, unsigned alpha, int stereo, CtrPackRange *range)
{
    CtrPackRange r=*range;
    for (unsigned i=0; i<count; ++i, ++out) {
        const G3dVertex *v=vertices+order[i];
        u32 color;
        memcpy(&color,&v->r,sizeof color);
        ctr_pack_point(out,v,(color&0xffffffu)|(alpha<<24),
                       stereo && v->ctr_perspective==1 && v->w>0,&r);
    }
    *range=r;
}

#ifdef CTR_LATE
#include "pica/late.inc"
#ifdef CTR_QUAD_STREAM
#include "pica/quads.inc"
#endif
#endif

/* Plain materials have one colour rule and one projection per draw. Gather
 * the indices first so the ARM11 doesn't alternate between random lookup
 * loads and dependent VFP operations at every corner. Keep short runs in
 * L1 and preserve exactly the first-use order of the general path. */
static void __attribute__((noinline)) ctr_plain_vertices(
    PicaVertex *restrict out, const G3dVertex *restrict vertices,
    const u16 *order, unsigned count, float du, float dv, unsigned alpha, int stereo)
{
#ifdef CTR_LATE
    if (ctr_late.active && ctr_late_copy(out,vertices,order,count,du,dv,alpha,stereo)) return;
#endif
    const unsigned stride=pica_stride();
    u8 *dst=(u8 *)out;
    for (unsigned i=0; i<count; ++i, dst+=stride) {
        const G3dVertex *v=vertices+order[i];
        const float x=v->x, y=v->y, z=v->z, w=v->w, s=v->s, t=v->t;
        /* Little endian on ARM11. Replace the perspective byte with the
         * draw's alpha and write all four channels together. */
        u32 color;
        memcpy(&color,&v->r,sizeof color);
        color=(color&0x00ffffffu)|(alpha<<24);
        /* Store the six common words directly. A temporary float array
         * makes devkitARM spill and reload the whole vertex on ARM11. */
        if (stride==sizeof(PicaVertex)) {
            PicaVertex *q=(PicaVertex *)dst;
            q->x=x*(1.f/4096); q->y=y*(1.f/4096);
            q->z=(z-w)*(1.f/8192); q->w=w*(1.f/4096);
            q->u=s*du; q->v=1.f-t*dv;
            q->right_x=stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f;
        } else {
            PicaMonoVertex *q=(PicaMonoVertex *)dst;
            q->x=x*(1.f/4096); q->y=y*(1.f/4096);
            q->z=(z-w)*(1.f/8192); q->w=w*(1.f/4096);
            q->u=s*du; q->v=1.f-t*dv;
        }
        memcpy(dst+stride-4,&color,sizeof color);
    }
}

static inline unsigned ctr_plain_corner(unsigned idx,unsigned base,u16 *remap,
                                        u16 *order,unsigned *count,unsigned *used)
{
    unsigned slot=remap[idx];
    if (slot<=base) {
        remap[idx]=slot=++*used;
        order[(*count)++]=idx;
    }
    return slot-1;
}

static inline void ctr_plain_run(PicaVertex *buffer,unsigned base,const G3dVertex *vertices,
                                  const u16 *order,unsigned count,float du,float dv,
                                  unsigned alpha,int stereo,int whole)
{
#ifdef CTR_QUAD_STREAM
    if (ctr_battle_vertices.allow &&
        ctr_battle_strip(base,vertices,order,count,du,dv,alpha,stereo,whole)) return;
#else
    (void)whole;
#endif
    ctr_plain_vertices(pica_at(buffer,base),vertices,order,count,du,dv,alpha,stereo);
}

static unsigned __attribute__((noinline)) ctr_plain_mesh(
    const G3dGeom *g, unsigned i, int wide, int crop, int stereo, float du, float dv,
    unsigned alpha, PicaVertex *buffer, PicaPacked *packed, CtrPackRange *range,
    u16 *elements, u16 *remap,
    unsigned *nvertices, unsigned *nindices)
{
    const G3dPoly *first=&g->polys[i];
#ifdef CTR_QUAD_STREAM
    if (CTR_RELAY_ACTIVE && first->count==4 && !packed) {
        unsigned next=ctr_quad_stream(g,i,wide,crop,stereo,du,dv,alpha,0,
                                      buffer,elements,remap,nvertices,nindices);
        if (next) return next;
    }
#endif
    const unsigned base=*nvertices;
    unsigned used=base, end=*nindices;
    static u16 order[256];
    unsigned count=0;
    do {
        const G3dPoly *poly=&g->polys[i];
        if (poly->teximage!=first->teximage || poly->pltt_base!=first->pltt_base ||
            poly->attr!=first->attr || poly->count-3u>1u) break;
        const u32 *src=g->idx+poly->first;
        if (crop!=(wide && !g->verts[*src].ctr_perspective)) break;
        const unsigned a=ctr_plain_corner(src[0],base,remap,order,&count,&used);
        const unsigned b=ctr_plain_corner(src[1],base,remap,order,&count,&used);
        const unsigned c=ctr_plain_corner(src[2],base,remap,order,&count,&used);
        elements[end]=a; elements[end+1]=b; elements[end+2]=c;
        end+=3;
        if (poly->count==4) {
            const unsigned d=ctr_plain_corner(src[3],base,remap,order,&count,&used);
            elements[end]=a; elements[end+1]=c; elements[end+2]=d;
            end+=3;
        }
        if (count>252) {
            if (packed) ctr_compact_vertices(packed+used-count,g->verts,order,count,alpha,stereo,range);
            else ctr_plain_run(buffer,used-count,g->verts,order,count,du,dv,alpha,stereo,0);
            count=0;
        }
    } while (++i<g->n_polys);
    if (count) {
        if (packed) ctr_compact_vertices(packed+used-count,g->verts,order,count,alpha,stereo,range);
        else ctr_plain_run(buffer,used-count,g->verts,order,count,du,dv,alpha,stereo,used-count==base);
    }
    *nvertices=used;
    *nindices=end;
    return i;
}
