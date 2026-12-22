#include "system/sortfast/translucent.inc"
/* Lists reserved for the GPU must leave the polygon array before a sort,
 * however small the scene is. */
#ifndef CTR_OBJECTS
#define CTR_OBJECTS 0
#endif

/* Reuse the wide renderer's conservative outcodes. A single inside
 * corner accepts the polygon. No new bounds or tests at the eye plane. */
static inline int ctr_reject_face(const G3dGeom *g, const G3dPoly *p)
{
    if (p->count-3u>1u) return 0;
    const u32 *idx=g->idx+p->first;
    const G3dVertex *v=g->verts;
    unsigned sides=ctr_outside(v+idx[0]);
    if (!sides) return 0;
    sides&=ctr_outside(v+idx[1]);
    if (!sides) return 0;
    sides&=ctr_outside(v+idx[2]);
    if (sides && p->count==4) sides&=ctr_outside(v+idx[3]);
    return sides!=0;
}

/* Run after wide eligibility and convergence have consumed the complete
 * stream. Merge the attribute walk with stable compaction and remember
 * the opaque prefix so the sorter only revisits the remaining suffix. */
static unsigned ctr_sort_visible(G3dGeom *g, int manual, u32 d3, u32 *unsup)
{
    const u32 n=g->n_polys;
    u32 kept=0, first=n;
#ifdef CTR_SCENERY
    u32 span=0,stop=0,saved=0;
    int cached=0,record=0;
    CtrScenery *s=NULL;
#endif
    for (u32 i=0;i<n;++i) {
#ifdef CTR_SCENERY
        if (i==stop) {
            s=span<ctr_scenery.n ? ctr_scenery.span+span : NULL;
            if (!s || i<s->first) {
                stop=s ? s->first : n;
                cached=record=0;
            } else {
                ++span;
                stop=i+s->polys;
#ifdef CTR_ATLAS
                if (s->omitted==2) {
                    kept=ctr_atlas_compact(s,g,kept,d3,&first,unsup);
                    i=stop-1;
                    continue;
                }
#endif
                if (s->hidden) {
                    if (G3D_ATTR_MODE(s->attr)==G3D_POLY_MODE_SHADOW)
                        *unsup|=G3D_HW_UNSUP_SHADOW;
                    if (ctr_collect) {
                        ++ctr_scenery_lists;
                        ctr_scenery_polys+=s->polys;
                    }
                    s->classified=1;
                    i=stop-1;
                    continue;
                }
                /* One GX list has a single live material. If the whole
                 * bound fits inside the nearest eye guard, compact the
                 * list in one move and check translucency only once. */
                if (s->interior) {
                    if (G3D_ATTR_MODE(s->attr)==G3D_POLY_MODE_SHADOW)
                        *unsup|=G3D_HW_UNSUP_SHADOW;
                    if (kept!=i) memmove(g->polys+kept,g->polys+i,s->polys*sizeof(G3dPoly));
                    u32 a=G3D_ATTR_ALPHA(s->attr);
                    if (!(d3&8u) && a && a!=31)
                        for (u32 k=0;k<s->polys;++k) g->polys[kept+k].attr|=31u<<16;
                    if (first==n && ctr_translucent(g->polys+kept)) first=kept;
                    if (ctr_collect) ctr_pan_inside+=s->polys;
                    kept+=s->polys;
                    i=stop-1;
                    continue;
                }
                cached=s->classified;
                record=!cached && stop<=CTR_SCENERY_FACES;
                if (cached && ctr_collect) ctr_scenery_tests+=s->polys;
                saved=kept;
            }
        }
#endif
        G3dPoly *p=g->polys+i;
        /* Unsupported shadows are reported even outside the viewport. */
        if (G3D_ATTR_MODE(p->attr)==G3D_POLY_MODE_SHADOW) *unsup|=G3D_HW_UNSUP_SHADOW;
#ifdef CTR_SCENERY
        const int reject=cached ? ctr_scenery.reject[i] : ctr_reject_face(g,p);
        if (record) {
            ctr_scenery.reject[i]=reject;
            if (i+1==stop) {
                s->classified=1;
                s->hidden=reject && kept==saved;
            }
        }
        if (reject) continue;
#else
        if (ctr_reject_face(g,p)) continue;
#endif
        if (!(d3&8u) && G3D_ATTR_ALPHA(p->attr)) p->attr|=31u<<16;
        if (first==n && ctr_translucent(p)) first=kept;
        if (kept!=i) g->polys[kept]=*p;
        ++kept;
    }
    g->n_polys=kept;
    if (first<kept && kept-first>1) {
        G3dGeom tail=*g;
        tail.polys+=first;
        tail.n_polys-=first;
        g3d_geom_sort(&tail,manual);
    }
    return n-kept;
}
