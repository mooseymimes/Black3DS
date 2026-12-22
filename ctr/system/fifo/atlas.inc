/* A pan changes all vertices by one clip-space translation. For each
 * side, a face survives when the largest signed margin of its corners
 * is nonnegative. Keep the smallest and largest such margin over eight
 * faces. This accounts for each corner's own W, including sloping
 * terrain whose nearest and leftmost corners can be very far apart. */
enum { CTR_PAN_FACES=8 };
static CtrPanBox ctr_pan_boxes[CTR_SCENERY_FACES/CTR_PAN_FACES];

/* A row of buildings can straddle a screen edge for the entire pan.
 * When the eight-face test is inconclusive, use each face's best corner
 * on each side. Quantize downward at one scale per shape. Retain only
 * four signed halfwords per polygon, including short strip tails. */
typedef struct { s16 side[4]; } CtrPanFace;
typedef struct { s32 accept[4],reject[4]; } CtrPanLimits;
static CtrPanFace ctr_pan_faces[CTR_SCENERY_FACES];
#ifndef __3DS__
static unsigned ctr_pan_individual,ctr_pan_uncertain,ctr_pan_early_in,ctr_pan_early_out;
#endif

static inline unsigned ctr_pan_scale(const s32 *b)
{
    u32 xy=0,w=0;
    for (unsigned k=0;k<6;++k) {
        const u32 m=ctr_view_magnitude(b[k]);
        if (k<4) { if (m>xy) xy=m; }
        else if (m>w) w=m;
    }
    /* The side magnitude is at most xy + 2*w + 1 (at W=-1 both
     * negative floor terms contribute -1). Use at least 15 bits so
     * small shapes need no shift and CLZ always has a nonzero input. */
    return 17u-__builtin_clz((xy+2*w+1)|32767u);
}

static inline void ctr_pan_limits(CtrPanLimits *l,const s32 *move,unsigned q)
{
    const s32 mask=(1<<q)-1;
    for (unsigned i=0;i<4;++i) {
        /* A lower bound must meet the exact edge to accept. Reject
         * only if the whole bin and both possible carries fall short. */
        l->accept[i]=(move[i]+mask)>>q;
        l->reject[i]=(move[i]-(i<2 ? 2 : 1))>>q;
    }
}

static inline int ctr_pan_face(const CtrPanFace *f,const CtrPanLimits *l,int positive)
{
    const s16 *m=f->side;
    if (m[0]>=l->accept[0] && m[1]>=l->accept[1] &&
        m[2]>=l->accept[2] && m[3]>=l->accept[3]) return 1;
    if (positive && (m[0]<l->reject[0] || m[1]<l->reject[1] ||
                     m[2]<l->reject[2] || m[3]<l->reject[3])) return -1;
    return 0;
}

static inline void ctr_pan_margin(s32 *d,s32 x,s32 y,s32 w)
{
    const s32 hx=w+(w>>2)+(w>>5),hy=w+(w>>6);
    d[0]=hx+x; d[1]=hx-x;
    d[2]=hy+y; d[3]=hy-y;
}

/* Triangle and quad strips use the same contiguous vertices as their
 * GX indices, in a different order. Read each vertex once, carrying
 * one shared edge into the following face for strip batches. */
static void __attribute__((noinline)) ctr_pan_box(CtrPanBox *box,const G3dVertex *v,
                                                 u32 width,u32 step,const fx32 *shift,
                                                 CtrPanFace *faces,u32 count,unsigned q)
{
    s32 near_w=INT32_MAX;
    s32 edge[4][4];
    for (u32 j=0;j<count;++j) {
        for (u32 k=j ? width-step : 0;k<width;++k,++v) {
            const s32 w=v->w-shift[3];
            if (w<near_w) near_w=w;
            ctr_pan_margin(edge[k],v->x-shift[0],v->y-shift[1],w);
        }
        for (u32 i=0;i<4;++i) {
            s32 best=edge[0][i];
            for (u32 k=1;k<width;++k)
                if (edge[k][i]>best) best=edge[k][i];
            faces[j].side[i]=(s16)(best>>q);
            if (!j || best<box->lo[i]) box->lo[i]=best;
            if (!j || best>box->hi[i]) box->hi[i]=best;
        }
        if (step<width) {
            memcpy(edge[0],edge[step],sizeof edge[0]);
            memcpy(edge[1],edge[step+1],sizeof edge[1]);
        }
    }
    box->near_w=near_w;
}

/* floor(a+b) differs from floor(a)+floor(b) by zero or one, even
 * with a negative offset. The X guard has two floor terms and Y has
 * one. Only decide outside beyond BOTH possible carries. Signed
 * 28-bit offsets and shifts keep all sums in range. */
static inline int ctr_pan_clip(const CtrPanBox *box,const s32 *move,s32 w)
{
    if (box->lo[0]>=move[0] && box->lo[1]>=move[1] &&
        box->lo[2]>=move[2] && box->lo[3]>=move[3]) return 1;
    if (box->near_w+w<=0) return 0;
    return box->hi[0]<move[0]-2 || box->hi[1]<move[1]-2 ||
           box->hi[2]<move[2]-1 || box->hi[3]<move[3]-1 ? -1 : 0;
}

/* Merge the exact face bounds while they are still hot. A complete
 * projected range can reject a sloped mesh whose nearest and farthest
 * vertices straddle the loose rectangular guard, or accept every face.
 * The sort still sees the original orientation, depth and material. */
static inline void ctr_pan_merge(CtrPanBox *all,const CtrPanBox *box,int first)
{
    if (first) { *all=*box; return; }
    for (unsigned k=0;k<4;k++) {
        if (box->lo[k]<all->lo[k]) all->lo[k]=box->lo[k];
        if (box->hi[k]>all->hi[k]) all->hi[k]=box->hi[k];
    }
    if (box->near_w<all->near_w) all->near_w=box->near_w;
}

static inline void ctr_pan_projected(CtrScenery *s)
{
    const fx32 *shift=s->shift;
    if (s->hidden || s->interior ||
        (u32)shift[0]+0x8000000u>=0x10000000u ||
        (u32)shift[1]+0x8000000u>=0x10000000u ||
        (u32)shift[3]+0x8000000u>=0x10000000u) return;
    s32 move[4];
    ctr_pan_margin(move,shift[0],shift[1],shift[3]);
    for (unsigned i=0;i<4;++i) move[i]=-128-move[i];
    const int clip=ctr_pan_clip(&s->projected,move,shift[3]);
    s->hidden=clip<0;
    s->interior=clip>0;
#ifndef __3DS__
    ctr_pan_early_in+=clip>0;
    ctr_pan_early_out+=clip<0;
#endif
}

/* A partially visible resident list can pan without rewriting all of GX.
 * For unresolved edge faces evaluate the original clip test on demand.
 * Relative deltas use GX wraparound, just like ctr_pan_restore. */
static inline int ctr_pan_reject(const G3dGeom *g,const G3dPoly *p,const u32 delta[3])
{
    const u32 *idx=g->idx+p->first;
    unsigned sides=15;
    for (u32 i=0;i<p->count && sides;++i) {
        const G3dVertex *v=g->verts+idx[i];
        G3dVertex point;
        point.x=(s32)(v->x+delta[0]);
        point.y=(s32)(v->y+delta[1]);
        point.w=(s32)(v->w+delta[2]);
        point.ctr_perspective=v->ctr_perspective;
        sides&=ctr_outside(&point);
    }
    return sides!=0;
}

/* Compile the topology of a static GX run directly into the live compact
 * stream. The original, stable index array is shared by captures and PICA.
 * Neither the material nor the caller's growable arrays are retained. */
static u32 ctr_atlas_compact(CtrScenery *s,G3dGeom *g,u32 kept,u32 d3,
                             u32 *first,u32 *unsup)
{
    const CtrMesh *m=s->mesh;
    u16 *visible=ctr_atlas_faces+s->first;
    u32 attr=s->attr;
    if (G3D_ATTR_MODE(attr)==G3D_POLY_MODE_SHADOW) *unsup|=G3D_HW_UNSUP_SHADOW;
    if (!(d3&8u) && G3D_ATTR_ALPHA(attr)) attr|=31u<<16;
    const G3dPoly material={0,3,attr,s->texture,s->palette};
    const int opaque=!ctr_translucent(&material);
    s->draw=opaque;
    G3dPoly *out=g->polys+kept;
    if (s->cached) {
        /* The visibility proof survives a pan only for an interior
         * object with no rejected polygons. */
        for (u32 i=0;i<s->visible;++i) {
            const u32 v=visible[i];
            out[i]=(G3dPoly){s->idx+(v>>1),3+(v&1),attr,s->texture,s->palette};
        }
        if (ctr_collect) {
            ctr_atlas_reused+=s->visible;
            ctr_scenery_tests+=s->polys;
        }
    } else {
        u32 offset=0,begin=0,n=0,changed=0;
        /* Complete groups own disjoint ranges even when first is unaligned.
         * ctr_scenery_start discards them on every layout or basis change. */
        CtrPanBox *boxes=ctr_pan_boxes+s->first/CTR_PAN_FACES;
        const fx32 *shift=s->shift;
        const u32 delta[3]={(u32)shift[0]-s->stored[0],
                            (u32)shift[1]-s->stored[1],
                            (u32)shift[3]-s->stored[3]};
        int grouped=CTR_STRIDEPAN_ACTIVE && !s->interior && s->safe && s->polys>=16 &&
                    (u32)shift[0]+0x8000000u<0x10000000u &&
                    (u32)shift[1]+0x8000000u<0x10000000u &&
                    (u32)shift[3]+0x8000000u<0x10000000u;
        s32 move[4]={0};
        unsigned q=0;
        CtrPanLimits limits={0};
        CtrPanFace *bounds=ctr_pan_faces+s->first;
        unsigned proven=0;
        if (grouped) {
            ctr_pan_margin(move,shift[0],shift[1],shift[3]);
            for (u32 i=0;i<4;++i) move[i]=-128-move[i];
            q=ctr_pan_scale(s->bounds);
            ctr_pan_limits(&limits,move,q);
        }
        u32 tested=0,decided=0;
        for (u32 b=0;b<m->batches;++b) {
            const u32 mode=m->points[begin].mode, width=3+(mode&1);
            const u32 len=m->ends[b]-begin;
            begin=m->ends[b];
            if (len<width) continue;
            const u32 count=mode==0 ? len/3 : mode==1 ? len/4 : mode==2 ? len-2 : (len-2)/2;
            u32 j=0;
            if (grouped) {
                const u32 step=mode<2 ? width : width-2;
                for (;j<count;) {
                    /* A final short strip owns faces, but no group box.
                     * A local scratch box avoids sharing the next list's
                     * first box even for unaligned polygon intervals. */
                    CtrPanBox tail;
                    const int full=count-j>=CTR_PAN_FACES;
                    const u32 nface=full ? CTR_PAN_FACES : count-j;
                    CtrPanBox *box=full ? boxes+tested++ : &tail;
                    if (!s->groups) {
                        ctr_pan_box(box,g->verts+s->base+begin-len+j*step,
                                    width,step,shift,bounds,nface,q);
                        ctr_pan_merge(&s->projected,box,bounds==ctr_pan_faces+s->first);
                    }
                    const int clip=full ? ctr_pan_clip(box,move,shift[3]) : 0;
                    const int positive=(full ? box->near_w : s->bounds[4])+shift[3]>0;
                    decided+=clip!=0;
                    j+=nface;
                    const CtrPanFace *range=bounds;
                    bounds+=nface;
                    if (clip<0) {
                        offset+=width*nface;
                        continue;
                    }
                    for (u32 k=0;k<nface;++k,offset+=width) {
                        G3dPoly p={s->idx+offset,width,attr,s->texture,s->palette};
                        if (!clip) {
                            const int selected=ctr_pan_face(range+k,&limits,positive);
                            proven+=selected!=0;
#ifndef __3DS__
                            ctr_pan_individual+=selected!=0;
                            ctr_pan_uncertain+=!selected;
#endif
                            if (selected<0 || (!selected &&
                                (s->deferred ? ctr_pan_reject(g,&p,delta) : ctr_reject_face(g,&p)))) continue;
                        }
                        const u16 face=(u16)((offset<<1)|(width-3));
                        changed|=visible[n]^face;
                        visible[n]=face;
                        out[n++]=p;
                    }
                }
            }
            for (;j<count;++j,offset+=width) {
                G3dPoly p={s->idx+offset,width,attr,s->texture,s->palette};
                if (!s->interior && (s->deferred ? ctr_pan_reject(g,&p,delta) : ctr_reject_face(g,&p))) continue;
                const u16 face=(u16)((offset<<1)|(width-3));
                changed|=visible[n]^face;
                visible[n]=face;
                out[n++]=p;
            }
        }
        if (grouped) {
            s->groups=1;
            if (ctr_collect) {
                ctr_scenery_tests+=proven;
                ctr_drift_total+=tested;
                ctr_drift_groups+=decided;
            }
        }
        /* Different camera, same surviving polygons. A count alone
         * cannot detect one face entering while another leaves. Compare
         * the ordered, collision-free (index offset, width) pairs before
         * allowing the resident renderer to reuse its triangle stream. */
        if (changed || s->visible!=n) s->triangles=0;
        s->visible=n;
        s->all=n==s->polys;
        s->cached=1;
    }
    if (ctr_collect) {
        ++ctr_atlas_runs;
        if (s->interior) ctr_pan_inside+=s->polys;
    }
    if (!opaque && s->visible && *first==g->n_polys) *first=kept;
    /* This path owns visibility, not the old per-face reject table. */
    s->classified=s->hidden=!s->visible;
    s->omitted=0;
    return kept+s->visible;
}
