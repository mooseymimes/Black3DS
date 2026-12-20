/* Cache exact clip bounds in the same fixed-point basis used for lighting
 * offsets. Translate the extrema for a pan. The guard is the
 * widest possible stereo frustum from ctr_outside(), at the farthest W.
 * Do not use the bounds if a translation could wrap a GX coordinate. */
static void ctr_scenery_bounds(CtrScenery *s,const CtrOffset *o)
{
    fx32 *b=s->bounds;
    b[0]=b[1]=o->x;
    b[2]=b[3]=o->y;
    b[4]=b[5]=o->w;
    s->min_near=s->min_far=INT32_MAX;
    s->depth_sum=0;
    u32 magnitude=0;
    for (u32 i=0;i<s->count;++i) {
        if (o[i].x<b[0]) b[0]=o[i].x;
        if (o[i].x>b[1]) b[1]=o[i].x;
        if (o[i].y<b[2]) b[2]=o[i].y;
        if (o[i].y>b[3]) b[3]=o[i].y;
        if (o[i].w<b[4]) b[4]=o[i].w;
        if (o[i].w>b[5]) b[5]=o[i].w;
        /* Restrict the small-coordinate path to signed 28-bit offsets.
         * Unsigned sums avoid undefined overflow on rejected inputs. */
        magnitude|=((u32)o[i].z+0x8000000u)|((u32)o[i].w+0x8000000u);
        const s32 near_z=(s32)((u32)o[i].w+o[i].z);
        const s32 far_z=(s32)((u32)o[i].w-o[i].z);
        if (near_z<s->min_near) s->min_near=near_z;
        if (far_z<s->min_far) s->min_far=far_z;
        s->depth_sum+=o[i].w;
    }
    for (u32 i=0;i<4;++i) magnitude|=(u32)b[i]+0x8000000u;
    s->safe=magnitude<0x10000000u;
}

/* The projection basis and vertex multiplicities are unchanged by a
 * translation. A whole list can contribute exactly to stereo focus if
 * the near/far, margin and central-third tests are unambiguous. A mixed
 * list falls back to the ordinary per-vertex calculation. */
static int ctr_pan_measure(CtrScenery *s)
{
    const fx32 *b=s->bounds,*t=s->shift;
    s->interior=0;
    if (!s->safe) return 0;
    for (unsigned k=0;k<4;k++)
        if ((u32)t[k]+0x8000000u>=0x10000000u) return 0;
    const s32 low=b[4]+t[3],high=b[5]+t[3];
    const s32 l=b[0]+t[0],r=b[1]+t[0],bottom=b[2]+t[1],top=b[3]+t[1];
    if (low>0) {
        const s32 x=low+(low>>2)+(low>>5)+128, y=low+(low>>6)+128;
        s->interior=l>=-x && r<=x && bottom>=-y && top<=y;
    }
    CtrViewStats v={.closest=INT32_MAX};
    if (high<16 || bottom>3*high || top < -3*high) {
        s->view=v;
        return 1;
    }
    if (low<16 || bottom < -3*low || top>3*low ||
        s->min_near+t[3]+t[2]<0 || s->min_far+t[3]-t[2]<0) return 0;
    /* For integer X and positive W, 32*X > 33*W iff X > W+floor(W/32).
     * A corner outside even the farthest margin proves the side flag.
     * A corner between the two limits needs its own W. */
    const s32 small=low+(low>>5),large=high+(high>>5);
    if ((l < -small && l>=-large) || (r>small && r<=large)) return 0;
    v.left=l < -large;
    v.right=r>large;
    if (l>2*high || r < -2*high || bottom>2*high || top < -2*high) {
        s->view=v;
        return 1;
    }
    if (l < -2*low || r>2*low || bottom < -2*low || top>2*low) return 0;
    v.closest=low; v.farthest=high; v.n=s->count;
    v.sum=s->depth_sum+(s64)s->count*t[3];
    const s32 inner=low/3,outer=high/3;
    if (l > -inner && r<inner && bottom > -inner && top<inner) {
        v.center_sum=v.sum;
        v.center_n=v.n;
    } else if (l<outer && r > -outer && bottom<outer && top > -outer) return 0;
    s->view=v;
    return 1;
}

/* Deferred G3D positions are from the last position actually stored at
 * this offset. A capture can ask for them after several pans, or after
 * this mesh was submitted again with different lights or a new basis.
 * Use only our saved delta. No mutable mesh data is needed. */
static void ctr_pan_restore(CtrScenery *s,G3dVertex *v)
{
    u32 delta[4];
    for (unsigned i=0;i<4;++i) delta[i]=(u32)s->shift[i]-s->stored[i];
    for (u32 i=0;i<s->count;++i,++v) {
        v->x=(s32)(v->x+delta[0]); v->y=(s32)(v->y+delta[1]);
        v->z=(s32)(v->z+delta[2]); v->w=(s32)(v->w+delta[3]);
    }
    s->deferred=0;
}

#ifdef CTR_ATLAS
/* An ordinary draw can gather several consecutive lists with matching
 * materials. Repair all pending lists with that texture before the first
 * CPU read, even if the draw starts in a different list. A software
 * fallback after sorting needs positions only, never polygon restoration. */
static inline u32 ctr_pan_bit(u32 texture)
{
    return 1u<<((texture*0x9e3779b9u)>>27);
}

static void ctr_pan_materialize(const G3dGeom *g,const G3dPoly *p)
{
    if (!ctr_scenery.pan_mask || (p && !(ctr_scenery.pan_mask&ctr_pan_bit(p->teximage))))
        return;
    for (u32 i=0;i<ctr_scenery.pan_count;++i) {
        CtrScenery *s=ctr_scenery.span+ctr_scenery.visible_pan[i];
        if (s->deferred && (!p || s->texture==p->teximage))
            ctr_pan_restore(s,g->verts+s->base);
    }
}
#endif

static int ctr_scenery_outside(const CtrScenery *s)
{
    const fx32 *b=s->bounds,*t=s->shift;
    const s64 w=(s64)b[5]+t[3];
    if ((s64)b[4]+t[3]<=0 || w>0x3fffffff) return 0;
    const s64 x=w+(w>>2)+(w>>5)+128, y=w+(w>>6)+128;
    const s64 l=(s64)b[0]+t[0],r=(s64)b[1]+t[0];
    const s64 low=(s64)b[2]+t[1],high=(s64)b[3]+t[1];
    return (l>=INT32_MIN && r < -x) || (r<=INT32_MAX && l>x) ||
           (low>=INT32_MIN && high < -y) || (high<=INT32_MAX && low>y);
}

/* Sort compacts polygon descriptors, but leaves the index stream intact.
 * Rebuild just the descriptors using the current material. This is also
 * the recovery path for a late switch to a capture or narrow view. */
static void ctr_scenery_emit(const CtrScenery *s,G3dGeom *g)
{
    const CtrMesh *m=s->mesh;
    G3dPoly *out=g->polys+s->first;
    u32 idx=s->idx,begin=0;
    for (u32 j=0;j<m->batches;++j) {
        const u32 mode=m->points[begin].mode,n=m->ends[j]-begin;
        const u32 width=3+(mode&1);
        begin=m->ends[j];
        if (n<width) continue;
        const u32 count=mode==0 ? n/3 : mode==1 ? n/4 : mode==2 ? n-2 : (n-2)/2;
        for (u32 i=0;i<count;++i,idx+=width)
            *out++=(G3dPoly){idx,width,s->attr,s->texture,s->palette};
    }
}

static void ctr_scenery_restore(void)
{
    for (u32 i=0;i<ctr_scenery.n;++i) {
        CtrScenery *s=ctr_scenery.span+i;
        if (s->deferred) ctr_pan_restore(s,g_hw.geom.verts+s->base);
        if (s->omitted) {
            ctr_scenery_emit(s,&g_hw.geom);
#ifdef CTR_ATLAS
            /* Small scenes and captures restore the entire GX list before
             * sorting. A fully opaque list stays contiguous in submission
             * order even if earlier translucent draws move behind it.
             * Only omitted lists have a verified, unchanged topology. */
            if (CTR_PRISM_ACTIVE && CTR_ATLAS_ENABLED &&
                s->first+s->polys<=PICA_POLYS && G3D_ATTR_ALPHA(s->attr)==31 &&
                !ctr_translucent(g_hw.geom.polys+s->first)) {
                /* A culled subset's indices never represent the full list.
                 * Keep its visibility cache invalid until compacted again. */
                if (!s->all) {
                    s->cached=0;
                    s->triangles=0;
                }
                s->draw=2;
                s->all=1;
                s->visible=s->polys;
            }
#endif
            s->omitted=0;
        }
    }
}

#ifdef CTR_ATLAS
#include "system/fifo/atlas.inc"
#endif

/* Capture all state that can change a lit vertex. The mesh key includes
 * the original packet bytes. Its generation changes on basis, material,
 * light or vector changes. Only the two live UV columns contribute. */
static CtrScenery *ctr_scenery_start(G3dGx *gx,const CtrMesh *m,const fx32 *shift,
                                    const fx32 *uv,int *reuse,int *topology)
{
    G3dGeom *g=gx->out;
    if (g!=&g_hw.geom || !m->polygons || ctr_scenery.n==CTR_SCENERY_SPANS) return NULL;
    const u32 i=ctr_scenery.n++;
    CtrScenery *s=ctr_scenery.span+i;
    const int layout=i<ctr_scenery.valid && s->mesh==m && s->base==g->n_verts;
    const int basis=layout && s->generation==m->lighting->generation;
    const int pose=basis && !memcmp(s->shift,shift,sizeof s->shift);
    *topology=layout && s->idx==g->n_idx && s->polys==m->polygons &&
              s->indices<=g->cap_idx-g->n_idx && s->polys<=g->cap_polys-g->n_polys;
#ifdef CTR_ATLAS
    const int atlas_layout=CTR_ATLAS_ENABLED && *topology && s->first==g->n_polys;
    s->draw=0;
#endif
    int material=basis && s->transformed==!!uv;
    if (uv) {
        const fx32 key[]={uv[0],uv[1],uv[4],uv[5],uv[8],uv[9],uv[12],uv[13]};
        if (material && memcmp(s->uv,key,sizeof key)) material=0;
        memcpy(s->uv,key,sizeof key);
    }
    s->transformed=!!uv;
    s->measured=pose && s->measured;
    s->classified=pose && s->classified && s->first==g->n_polys;
    s->mesh=m;
    s->generation=m->lighting->generation;
    s->base=g->n_verts;
    s->count=m->count;
    s->first=g->n_polys;
    s->idx=g->n_idx;
    s->attr=gx->poly_attr_pending;
    s->texture=gx->teximage;
    s->palette=gx->pltt_base;
    const int stored=pose && !s->deferred;
    if (!pose && !s->deferred && basis) memcpy(s->stored,s->shift,sizeof s->stored);
    memcpy(s->shift,shift,sizeof s->shift);
    if (!basis) ctr_scenery_bounds(s,m->lighting->offsets);
    if (!s->classified) s->hidden=ctr_scenery_outside(s);
    s->summary=!pose && ctr_pan_measure(s);
#ifdef CTR_ATLAS
    if (!atlas_layout || (!pose && !(s->interior && s->all))) {
        s->cached=0;
        s->triangles=0;
    }
    if (!atlas_layout || !basis) s->groups=0;
#endif
    if (s->summary) s->measured=1;
    /* Hidden lists need no CPU positions for culling. In mono a pair of
     * translated samples may prove the view before a full measurement.
     * Captures and narrow views restore positions and descriptors together. */
    s->deferred=!stored && basis && *topology && s->hidden &&
        (s->measured || (CTR_STRIDEPAN_ACTIVE && !eidos3ds_depth));
    if (s->deferred && ctr_collect) ctr_pan_deferred+=s->count;
#ifdef CTR_ATLAS
    /* Opaque lists don't need translucent depth keys. Partial lists must
     * have valid object-space boxes and go through atlas compaction,
     * which clips against this frame's translation. The GPU slot must
     * still pass every live check in ctr_rigid_stage. */
    if (CTR_STRIDEPAN_ACTIVE && atlas_layout && !stored && material &&
        s->movable && (s->interior || s->groups) && !s->hidden &&
        s->first+s->polys<=CTR_SCENERY_FACES && s->indices<=32768 && s->polys>=4 &&
        G3D_ATTR_ALPHA(s->attr)==31 &&
        (s->measured || !eidos3ds_depth)) {
        const G3dPoly p={0,3,s->attr,s->texture,s->palette};
        if (!ctr_translucent(&p)) {
            s->deferred=1;
            ctr_scenery.visible_pan[ctr_scenery.pan_count++]=i;
            ctr_scenery.pan_mask|=ctr_pan_bit(s->texture);
        }
    }
    s->movable=0;
#endif
    s->omitted=0;
    *reuse=((stored || s->deferred) ? CTR_KEEP_POSITION : 0) | (material ? CTR_KEEP_MATERIAL : 0);
    if (stored && material && ctr_collect)
        ctr_scenery_verts+=s->count;
    return s;
}

static void ctr_scenery_batches(G3dGx *gx,const CtrMesh *m,CtrScenery *s,int topology)
{
    G3dGeom *g=gx->out;
    if (!topology) {
        ctr_mesh_batches(gx,m);
        if (s) {
            s->polys=g->n_polys-s->first;
            s->indices=g->n_idx-s->idx;
            if (s->polys!=m->polygons) --ctr_scenery.n;
        }
        return;
    }
    /* Skip complete objects at submission. Preserve the exact RAM
     * counters seen by GX reads and the state left by the last END. */
    if (s->hidden) s->omitted=1;
#ifdef CTR_ATLAS
    else if (CTR_ATLAS_ENABLED && s->first+s->polys<=CTR_SCENERY_FACES &&
             s->indices<=32768 && s->polys>=4) s->omitted=2;
#endif
    else ctr_scenery_emit(s,g);
    g->n_verts+=m->count;
    g->n_polys+=s->polys;
    g->n_idx+=s->indices;
    gx->poly_attr=gx->poly_attr_pending;
    gx->begin_mode=m->points[m->count-1].mode;
    gx->batch_first=s->base+(m->batches>1 ? m->ends[m->batches-2] : 0);
    gx->batch_count=gx->batch_open=0;
}

/* The backing array may still be anchored to a much earlier camera.
 * Translate just the sampled point, with the same wrapping additions as
 * ctr_pan_restore. Leave the anchor untouched for the next camera move. */
static inline CtrViewStats ctr_pan_sample(const CtrScenery *s,const G3dVertex *v)
{
    if (!s->deferred) return ctr_view_measure(v,1);
    G3dVertex point=*v;
    point.x=(s32)((u32)v->x+s->shift[0]-s->stored[0]);
    point.y=(s32)((u32)v->y+s->shift[1]-s->stored[1]);
    point.z=(s32)((u32)v->z+s->shift[2]-s->stored[2]);
    point.w=(s32)((u32)v->w+s->shift[3]-s->stored[3]);
    return ctr_view_measure(&point,1);
}

/* A subset can prove a mono scene is wide. Side flags only accumulate
 * and increasing farthest by N can raise the threshold by at most N.
 * An inconclusive sample always takes the complete path. */
static int ctr_mono_wide(const G3dGeom *g,CtrViewStats *proof)
{
    unsigned summarized=0,reused=0;
    for (u32 i=0;i<ctr_scenery.n;++i) {
        const CtrScenery *s=ctr_scenery.span+i;
        if (s->measured) {
            if (s->summary) summarized+=s->count;
            else reused+=s->count;
            ctr_view_add(proof,&s->view);
        } else if (s->count) {
            const G3dVertex *v=g->verts+s->base;
            CtrViewStats sample=ctr_pan_sample(s,v);
            ctr_view_add(proof,&sample);
            if (s->count>1) {
                sample=ctr_pan_sample(s,v+s->count-1);
                ctr_view_add(proof,&sample);
            }
        }
        if (proof->n && proof->left && proof->right &&
            proof->farthest-proof->closest>=proof->farthest/32) {
            if (ctr_collect) {
                ctr_pan_views+=summarized;
                ctr_scenery_views+=reused;
            }
            return 1;
        }
    }
    return 0;
}

static int ctr_scenery_view(const G3dGeom *g,int direct)
{
    if (!direct || !g->n_polys || !ctr_scenery.n) return ctr_begin_view(g,direct);
#ifdef __3DS__
    /* The diagnostic hash reads every submitted position after sorting,
     * even those of lists entirely outside the current view. */
    if (hw3d_env(HW3D_ENV_DEBUG_G3D_HASH)) {
        for (u32 i=0;i<ctr_scenery.n;++i) {
            CtrScenery *s=ctr_scenery.span+i;
            if (s->deferred) ctr_pan_restore(s,g->verts+s->base);
        }
    }
#endif
    if (CTR_STRIDEPAN_ACTIVE && !eidos3ds_depth && g->n_polys>=1024) {
        CtrViewStats proof={.closest=INT32_MAX};
        if (ctr_collect) ++ctr_drift_checks;
        if (ctr_mono_wide(g,&proof)) {
            if (ctr_collect) ++ctr_drift_mono;
            return ctr_view_mono_field();
        }
    }
    CtrViewStats total={.closest=0x7fffffff};
    u32 pos=0;
    for (u32 i=0;i<ctr_scenery.n;++i) {
        CtrScenery *s=ctr_scenery.span+i;
        if (pos<s->base) {
            CtrViewStats gap=ctr_view_measure(g->verts+pos,s->base-pos);
            ctr_view_add(&total,&gap);
        }
        if (!s->measured) {
            /* A mono margin proof can skip whole lists. If the proof
             * failed, measure this one at the actual camera position. */
            if (s->deferred) ctr_pan_restore(s,g->verts+s->base);
            s->view=ctr_view_measure(g->verts+s->base,s->count);
            s->measured=1;
        } else if (ctr_collect) {
            if (s->summary) ctr_pan_views+=s->count;
            else ctr_scenery_views+=s->count;
        }
        ctr_view_add(&total,&s->view);
        pos=s->base+s->count;
    }
    if (pos<g->n_verts) {
        CtrViewStats tail=ctr_view_measure(g->verts+pos,g->n_verts-pos);
        ctr_view_add(&total,&tail);
    }
    return ctr_view_finish(&total);
}
