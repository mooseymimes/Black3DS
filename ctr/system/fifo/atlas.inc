/* Eight consecutive faces in a single GX batch span a contiguous range
 * of object points, including both kinds of strips. Keep their extrema
 * before translation. Whole groups can move across a screen edge while
 * their neighbours still need the exact per-corner clip test. */
enum { CTR_PAN_FACES=8 };
typedef struct { s32 l,r,b,t,near_w,far_w; } CtrPanBox;
static CtrPanBox ctr_pan_boxes[CTR_SCENERY_FACES/CTR_PAN_FACES];

static void __attribute__((noinline)) ctr_pan_box(CtrPanBox *box,const G3dVertex *v,
                                                 u32 n,const fx32 *shift)
{
    s32 l=v->x,r=l,b=v->y,t=b,near_w=v->w,far_w=near_w;
    for (u32 i=1;i<n;++i) {
        if (v[i].x<l) l=v[i].x;
        if (v[i].x>r) r=v[i].x;
        if (v[i].y<b) b=v[i].y;
        if (v[i].y>t) t=v[i].y;
        if (v[i].w<near_w) near_w=v[i].w;
        if (v[i].w>far_w) far_w=v[i].w;
    }
    *box=(CtrPanBox){l-shift[0],r-shift[0],b-shift[1],t-shift[1],
                     near_w-shift[3],far_w-shift[3]};
}

/* Same guard and rounding as ctr_outside. Shift and offset are both
 * signed 28-bit here. An eye-plane crossing always uses the slow path. */
static inline int ctr_pan_clip(const CtrPanBox *box,const fx32 *shift)
{
    s32 near_w=box->near_w+shift[3],far_w=box->far_w+shift[3];
    if (near_w<=0) return 0;
    s32 l=box->l+shift[0],r=box->r+shift[0];
    s32 b=box->b+shift[1],t=box->t+shift[1];
    s32 x=near_w+(near_w>>2)+(near_w>>5)+128, y=near_w+(near_w>>6)+128;
    if (l>=-x && r<=x && b>=-y && t<=y) return 1;
    x=far_w+(far_w>>2)+(far_w>>5)+128;
    y=far_w+(far_w>>6)+128;
    return r < -x || l>x || t < -y || b>y ? -1 : 0;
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
        u32 offset=0,begin=0,n=0;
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
                for (;j+CTR_PAN_FACES<=count;j+=CTR_PAN_FACES) {
                    CtrPanBox *box=boxes+tested++;
                    if (!s->groups)
                        ctr_pan_box(box,g->verts+s->base+begin-len+j*step,
                                    (CTR_PAN_FACES-1)*step+width,shift);
                    const int clip=ctr_pan_clip(box,shift);
                    decided+=clip!=0;
                    if (clip<0) {
                        offset+=width*CTR_PAN_FACES;
                        continue;
                    }
                    for (u32 k=0;k<CTR_PAN_FACES;++k,offset+=width) {
                        G3dPoly p={s->idx+offset,width,attr,s->texture,s->palette};
                        if (!clip && (s->deferred ? ctr_pan_reject(g,&p,delta) : ctr_reject_face(g,&p))) continue;
                        visible[n]=(u16)((offset<<1)|(width-3));
                        out[n++]=p;
                    }
                }
            }
            for (;j<count;++j,offset+=width) {
                G3dPoly p={s->idx+offset,width,attr,s->texture,s->palette};
                if (!s->interior && (s->deferred ? ctr_pan_reject(g,&p,delta) : ctr_reject_face(g,&p))) continue;
                visible[n]=(u16)((offset<<1)|(width-3));
                out[n++]=p;
            }
        }
        if (grouped) {
            s->groups=1;
            if (ctr_collect) {
                ctr_drift_total+=tested;
                ctr_drift_groups+=decided;
            }
        }
        s->visible=n;
        s->all=n==s->polys;
        s->cached=1;
        s->triangles=0;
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
