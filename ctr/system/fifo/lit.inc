/* Lit rigid display lists only. Each normal is evaluated under the light
 * state at submission, independent of the object's position. Translation
 * never contributes to the GX normal matrix's directional product. */
static void ctr_lit_colors(CtrMesh *m, const G3dGx *gx, u32 mask)
{
    CtrLighting *l=m->lighting;
    if (l->mask==mask && !memcmp(l->direction,gx->mtx.vec.m,sizeof l->direction)
        && !memcmp(&l->light,&g_hw.light,sizeof l->light)) return;
    l->light=g_hw.light;
    l->mask=mask;
    memcpy(l->direction,gx->mtx.vec.m,sizeof l->direction);
    ++l->generation;
    u32 last=0;
    u16 color=0;
    for (u32 i=0;i<m->count;++i) {
        CtrPoint *p=m->points+i;
        if (!i || last!=p->normal) {
            last=p->normal;
            color=g3d_light_normal(&l->light,&gx->mtx.vec,last,mask);
        }
        p->r=(color&31)*255/31;
        p->g=((color>>5)&31)*255/31;
        p->b=((color>>10)&31)*255/31;
        p->flags|=CTR_MESH_RGB;
    }
}

#ifdef CTR_RIGID
#include "system/stride.h"
#include "system/fifo/rigid.inc"
#endif
#ifdef CTR_SCENERY
#include "system/fifo/scenery.inc"
#endif

/* GX truncates the dot product BEFORE adding the translation. Cache that
 * exact signed result. A camera pan changes only the four additions.
 * Keep full GX positions for culling, convergence and software fallbacks. */
static int ctr_lit_submit(G3dGx *gx,CtrMesh *m)
{
    const u32 mask=G3D_ATTR_LIGHTS(gx->poly_attr_pending);
    if (!mask) return 0;
    ctr_lit_colors(m,gx,mask);
    CtrLighting *l=m->lighting;
    const fx32 *c=g3d_mtx_stack_clip(&gx->mtx)->m;
    if (!l->offsets && m->count>=24 && (m->points[0].flags&CTR_MESH_ST))
        l->offsets=ctr_pose_alloc(m->count*sizeof(CtrOffset));
    if (!l->offsets) {
        ctr_mesh_transform(gx,m,0);
    } else {
        const u32 base=gx->out->n_verts;
        G3dVertex *v=gx->out->verts+base;
        const u8 perspective=!!(gx->mtx.proj.m[3]|gx->mtx.proj.m[7]|gx->mtx.proj.m[11]);
        if (!l->projected || memcmp(l->basis,c,sizeof l->basis)) {
            memcpy(l->basis,c,sizeof l->basis);
            l->projected=1;
            ++l->generation;
            for (u32 i=0;i<m->count;++i) {
                const CtrPoint *p=m->points+i;
                CtrOffset *o=l->offsets+i;
                if (p->reuse) *o=o[-(int)p->reuse];
                else {
                    const fx32 x=p->x,y=p->y,z=p->z;
                    o->x=ctr_mesh_dot(c,x,y,z)-c[12];
                    o->y=ctr_mesh_dot(c+1,x,y,z)-c[13];
                    o->z=ctr_mesh_dot(c+2,x,y,z)-c[14];
                    o->w=ctr_mesh_dot(c+3,x,y,z)-c[15];
                }
            }
        } else {
#ifdef __3DS__
            if (ctr_collect) ctr_basis_points+=m->count;
#endif
        }
        const CtrPoint *p=m->points;
        const CtrOffset *o=l->offsets;
        const fx32 *uv=gx->teximage>>30==1 ? gx->mtx.tex.m : NULL;
#ifdef CTR_SCENERY
        int reuse=0,topology=0;
        CtrScenery *scene=perspective ? ctr_scenery_start(gx,m,c+12,uv,&reuse,&topology) : NULL;
        if (reuse==CTR_KEEP_MATERIAL) {
            /* A camera pan can move a list without changing any material
             * attributes. Preserve object coordinates for field lighting. */
            for (u32 i=0;i<m->count;++i,++v,++o) {
                v->x=o->x+c[12]; v->y=o->y+c[13];
                v->z=o->z+c[14]; v->w=o->w+c[15];
            }
        } else if (reuse==CTR_KEEP_POSITION) {
            /* The camera is stationary but a water texture is moving. */
            for (u32 i=0;i<m->count;++i,++v,++p) {
                if (uv) {
                    v->s=(s32)(((s64)p->s*uv[0]+(s64)p->t*uv[4]+uv[8]+uv[12])>>12);
                    v->t=(s32)(((s64)p->s*uv[1]+(s64)p->t*uv[5]+uv[9]+uv[13])>>12);
                } else { v->s=p->s; v->t=p->t; }
            }
        } else if (!reuse)
#endif
        for (u32 i=0;i<m->count;++i,++v,++o,++p) {
            v->ox=p->x; v->oy=p->y; v->oz=p->z;
            v->x=o->x+c[12]; v->y=o->y+c[13];
            v->z=o->z+c[14]; v->w=o->w+c[15];
            /* Scrolling textures change UVs independently of the camera.
             * Apply the live texture matrix without redoing four dot products. */
            if (uv) {
                v->s=(s32)(((s64)p->s*uv[0]+(s64)p->t*uv[4]+uv[8]+uv[12])>>12);
                v->t=(s32)(((s64)p->s*uv[1]+(s64)p->t*uv[5]+uv[9]+uv[13])>>12);
            } else { v->s=p->s; v->t=p->t; }
            v->r=p->r; v->g=p->g; v->b=p->b;
            v->ctr_perspective=perspective;
        }
#ifdef CTR_SCENERY
        ctr_scenery_batches(gx,m,scene,topology);
#else
        ctr_mesh_batches(gx,m);
#endif
#ifdef CTR_RIGID
        int upload=perspective;
#ifdef CTR_ATLAS
        /* Town maps submit more geometry than fits in the PICA tail.
         * Keep capacity for visible lists. GX still owns every original
         * position and index, so captures and narrow views can draw via
         * the ordinary gatherer even if the final view changes. */
        if (CTR_STRIDE_ACTIVE && scene && scene->hidden && ctr_scenery.valid>=24 &&
            m->count>=48 && upload) {
            upload=0;
            if (ctr_collect) ctr_glide_hidden+=m->count;
        }
#endif
        if (upload) {
            if (!uv && m->count>=96) ctr_rigid_record(m,base,c+12);
            else if (m->count>=48) ctr_rigid_candidate(m,base,c+12,uv);
        }
#endif
    }
    /* NORMAL also updates the current normal seen by subsequent lists.
     * ctr_mesh_submit restores colour and the exact command counters. */
    g3d_gx_exec(gx,0x21,&m->points[m->count-1].normal);
    return 1;
}
