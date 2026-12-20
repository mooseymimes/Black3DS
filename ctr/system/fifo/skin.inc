/* Skinning for the opaque prefix of a DS feedback capture. A vertex picks
 * exactly one position stack entry. Keep the projection and position as
 * they were at FIFO submission, even when that slot changes before swap. */
#include "system/prism.h"
enum { CTR_SKIN_DRAWS=24, CTR_SKIN_MATRICES=128, CTR_SKIN_PALETTE=27 };
typedef struct {
    const CtrMesh *mesh;
    u32 first, polys, matrix, count;
    u32 attr, teximage, palette, end_idx;
    u8 map[1+G3D_POS_STACK_DEPTH], perspective;
    s32 depth;
} CtrSkin;

static struct {
    CtrSkin draw[CTR_SKIN_DRAWS];
    G3dMtx clip[CTR_SKIN_MATRICES];
    u32 n, matrices, vertices, polygons, resident;
} ctr_skin;

/* Only the immutable points and connectivity occupy persistent GPU
 * storage. Textures, palettes, material flags and matrices are live. */
static struct {
    const CtrMesh *mesh;
    u32 width, height, end;
} ctr_uploaded[CTR_SKIN_DRAWS];
static u32 ctr_uploaded_count;

#ifdef CTR_JOINT
static int ctr_skin_capture(void);
#include "system/fifo/joint.inc"
#endif

static void ctr_skin_reset(void)
{
#ifdef CTR_JOINT
    ctr_joint.n=ctr_joint.matrices=0;
#endif
    ctr_skin.n=ctr_skin.matrices=ctr_skin.vertices=ctr_skin.polygons=0;
    ctr_skin.resident=0;
}

/* The swap resets RAM cursors, leaving the contiguous opaque prefix intact.
 * A software fallback materializes (and resets) it before this point.
 * A hard reset, arena recycle or a frame without skin drops residency. */
static void ctr_skin_finish(int submitted)
{
    u32 n=ctr_skin.n;
    ctr_skin_reset();
    if (submitted && CTR_PRISM_ACTIVE) ctr_skin.resident=n;
}

static u32 ctr_skin_opaque_prefix(void)
{
    return CTR_PRISM_ACTIVE ? ctr_skin.polygons : 0;
}

static unsigned ctr_skin_faces;
unsigned ctr_prism_skin_faces(void)
{
    unsigned n=ctr_skin_faces;
    ctr_skin_faces=0;
    return n;
}

static void ctr_skin_invalidate(void)
{
    ctr_uploaded_count=0;
#ifdef CTR_JOINT
    ctr_joint.uploaded=0;
#endif
}

/* Any change to the capture mode, a software fallback or recycling the
 * decoded arena must leave fully populated GX vertices for CPU readers. */
static void ctr_skin_materialize(void)
{
    G3dVertex *v=g_hw.geom.verts;
    for (u32 i=0;i<ctr_skin.n;++i) {
        const CtrSkin *d=&ctr_skin.draw[i];
        for (u32 j=0;j<d->mesh->count;++j,++v) {
            const CtrPoint *p=d->mesh->points+j;
            const fx32 *c=ctr_skin.clip[d->matrix+d->map[p->slot]].m;
            v->ox=p->x; v->oy=p->y; v->oz=p->z;
            v->x=ctr_mesh_dot(c,p->x,p->y,p->z);
            v->y=ctr_mesh_dot(c+1,p->x,p->y,p->z);
            v->z=ctr_mesh_dot(c+2,p->x,p->y,p->z);
            v->w=ctr_mesh_dot(c+3,p->x,p->y,p->z);
            v->s=p->s; v->t=p->t;
            v->r=p->r; v->g=p->g; v->b=p->b;
            v->ctr_perspective=d->perspective;
        }
    }
    ctr_skin_reset();
}

static int ctr_skin_capture(void)
{
    u32 cap=bw_io_read32(G2D_HW_DISPCAPCNT);
    return cap==0xc033040cu || cap==0xc0330808u;
}

static void ctr_skin_begin_swap(void)
{
    if (!ctr_skin.n) return;
    if (!ctr_skin_capture() || g_snap_on || g_tr.on || g_skip_raster ||
        g_scale!=1 || g_hw.viewport!=FULL_VIEWPORT ||
        hw3d_env(HW3D_ENV_DEBUG_G3D_HASH) || getenv("EIDOS_G3D_POLYS") ||
        getenv("EIDOS_G3D_SKIP"))
        ctr_skin_materialize();
}

static int ctr_skin_defer(G3dGx *gx,const CtrMesh *m)
{
    G3dGeom *g=gx->out;
    const u32 attr=gx->poly_attr_pending, flags=m->points->flags;
    /* The sorter reads clip coordinates only for translucent polygons.
     * Require a contiguous prefix of opaque, unlit 4bpp materials whose
     * colour and untransformed UV are defined by the list itself. */
    if (g!=&g_hw.geom || g->n_verts!=ctr_skin.vertices ||
        g->n_polys!=ctr_skin.polygons || ctr_skin.n==CTR_SKIN_DRAWS ||
        (attr&0x1f003fu)!=0x1f0000u || !(attr&0xc0u) ||
        (gx->teximage>>26)!=3 || m->points->slot ||
        (flags&(CTR_MESH_RGB|CTR_MESH_ST))!=(CTR_MESH_RGB|CTR_MESH_ST) ||
        !m->polygons || m->count>4*m->polygons ||
        m->count>PICA_CORNERS-g->n_verts || !ctr_skin_capture() ||
        !pica_skin_available()) return 0;
    const u32 count=1+__builtin_popcount(m->slots);
    if (count>CTR_SKIN_PALETTE || count>CTR_SKIN_MATRICES-ctr_skin.matrices)
        return 0;
    CtrSkin *d=ctr_skin.draw+ctr_skin.n;
    /* Only reuse a matching sequence starting at index and vertex zero.
     * A single changed batch can shift all subsequent offsets. The decoded
     * mesh's identity is valid only until the next arena recycle. */
    const int resident=ctr_skin.n<ctr_skin.resident && d->mesh==m &&
        d->attr==attr && d->teximage==gx->teximage && d->palette==gx->pltt_base &&
        d->first==g->n_polys && d->end_idx<=g->cap_idx &&
        d->polys<=g->cap_polys-g->n_polys &&
        g->n_idx==(ctr_skin.n ? d[-1].end_idx : 0);
    if (!resident) ctr_skin.resident=0;
    ++ctr_skin.n;
    d->attr=attr; d->teximage=gx->teximage; d->palette=gx->pltt_base;
    d->mesh=m; d->first=g->n_polys;
    d->matrix=ctr_skin.matrices;
    d->count=count;
    d->perspective=!!(gx->mtx.proj.m[3]|gx->mtx.proj.m[7]|gx->mtx.proj.m[11]);
    G3dMtx *clip=ctr_skin.clip+d->matrix;
    ctr_skin.matrices+=count;
    d->map[0]=0;
    clip[0]=*g3d_mtx_stack_clip(&gx->mtx);
    u32 last=0,n=1;
    for (u32 mask=m->slots;mask;mask&=mask-1) {
        last=1+__builtin_ctz(mask);
        ctr_mesh_restore(gx,m,last);
        d->map[last]=n;
        clip[n++]=*g3d_mtx_stack_clip(&gx->mtx);
    }
    /* Subsequent lists inherit the final restore in command order. */
    u32 final=m->points[m->count-1].slot;
    if (last!=final) {
        ctr_mesh_restore(gx,m,final);
        (void)g3d_mtx_stack_clip(&gx->mtx);
    }
    if (resident) {
        /* Preserve the final BEGIN/END register state. Matrix snapshots
         * above and the live texture binding at stage time still run. */
        const u32 first=m->batches>1 ? m->ends[m->batches-2] : 0;
        gx->batch_first=g->n_verts+first;
        gx->begin_mode=m->points[first].mode;
        gx->poly_attr=attr;
        gx->batch_count=gx->batch_open=0;
        g->n_verts+=m->count;
        g->n_polys+=d->polys;
        g->n_idx=d->end_idx;
        if (ctr_collect) ctr_skin_faces+=d->polys;
    } else {
        ctr_mesh_batches(gx,m);
        d->end_idx=g->n_idx;
    }
    d->polys=g->n_polys-d->first;
    ctr_skin.vertices=g->n_verts;
    ctr_skin.polygons=g->n_polys;

    /* Three rows per joint fit up to 27 joints alongside the regular
     * shader uniforms. Only accept a constant Z-W across every joint.
     * Subtract in fixed point to preserve the narrow depth interval. */
    d->depth=(s32)((u32)clip[0].m[14]-(u32)clip[0].m[15]);
    for (u32 i=0;i<count;++i) {
        const fx32 *c=clip[i].m;
        if (c[2]!=c[3] || c[6]!=c[7] || c[10]!=c[11] ||
            (s64)c[14]-c[15]!=d->depth || d->polys!=m->polygons) {
            ctr_skin_materialize();
            break;
        }
    }
    return 1;
}

/* The buffer starts with exactly this sequence of object-space draws.
 * A changed list invalidates the remaining offsets. Nothing is submitted
 * until the complete scene has passed the normal GPU guards. */
static int ctr_skin_stage(PicaVertex *buffer,u16 *elements,unsigned *used,
                          unsigned *end,unsigned *first_poly)
{
    const G3dGeom *g=&g_hw.geom;
    const u32 old=ctr_uploaded_count;
    ctr_uploaded_count=0;
    if (!ctr_skin.n) return 1;
    unsigned nv=0, ni=0, reused=0;
    int changed=0;
    for (u32 i=0;i<ctr_skin.n;++i) {
        const CtrSkin *d=&ctr_skin.draw[i];
        const CtrMesh *m=d->mesh;
        const G3dPoly *p=g->polys+d->first;
        const G3dTexture *tex=lookup(NULL,d->first);
        unsigned w=tex ? tex->width : 0, h=tex ? tex->height : 0;
        if (tex && (!w || !h)) return 0;
        unsigned start=ni;
        if (!changed && i<old && ctr_uploaded[i].mesh==m &&
            ctr_uploaded[i].width==w && ctr_uploaded[i].height==h) {
            ni=ctr_uploaded[i].end;
            reused+=m->count;
        } else {
            changed=1;
            float du=tex ? 1.f/(16*w) : 0,dv=tex ? 1.f/(16*h) : 0;
            for (u32 j=0;j<m->count;++j) {
                const CtrPoint *v=m->points+j;
                buffer[nv+j]=(PicaVertex){
                    v->x*(1.f/4096),v->y*(1.f/4096),v->z*(1.f/4096),1.f,
                    v->s*du,1.f-v->t*dv,3*d->map[v->slot],v->r,v->g,v->b,31};
            }
            for (u32 j=0;j<d->polys;++j) {
                const u32 *idx=g->idx+p[j].first;
                elements[ni++]=idx[0]; elements[ni++]=idx[1]; elements[ni++]=idx[2];
                if (p[j].count==4) {
                    elements[ni++]=idx[0]; elements[ni++]=idx[2]; elements[ni++]=idx[3];
                }
            }
            ctr_uploaded[i].mesh=m;
            ctr_uploaded[i].width=w;
            ctr_uploaded[i].height=h;
            ctr_uploaded[i].end=ni;
        }
        if (!pica_batch(tex ? tex->rgba : NULL,w,h,g_lookup_hash,
                        (p->teximage>>16)&15,p->attr,start,ni-start,PICA_WORLD) ||
            !pica_skin_batch((const int *)ctr_skin.clip[d->matrix].m,d->count,d->depth))
            return 0;
        nv+=m->count;
    }
    pica_skin_prefix(nv,ni,changed);
    ctr_uploaded_count=ctr_skin.n;
    *used=nv; *end=ni; *first_poly=ctr_skin.polygons;
    if (ctr_collect) { ctr_skin_points+=nv; ctr_skin_reused+=reused; }
    return 1;
}
