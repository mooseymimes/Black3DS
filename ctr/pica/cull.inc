/* Test in the original GX clip space after convergence and wide eligibility
 * are chosen. Both eyes fit in X/W = +/- (1 + 3/160) / 0.8. Use 1.28125
 * plus a fixed guard for rounding. Never reject a crossing of the eye plane,
 * a 2D layer, or a primitive with vertices outside different edges. */
static inline unsigned ctr_outside(const G3dVertex *v)
{
    s32 w=v->w;
    if (v->ctr_perspective!=1 || w<=0 || w>0x3fffffff) return 0;
    s32 x=w+(w>>2)+(w>>5)+128;
    s32 y=w+(w>>6)+128;
    return (v->x < -x) | ((v->x > x)<<1) |
           ((v->y < -y)<<2) | ((v->y > y)<<3);
}

static unsigned ctr_cull_wide(G3dGeom *g)
{
    unsigned n=g->n_polys, kept=0;
    for (unsigned i=0;i<n;++i) {
        const G3dPoly *p=&g->polys[i];
        if (p->count==3 || p->count==4) {
            const u32 *idx=g->idx+p->first;
            unsigned sides=ctr_outside(g->verts+idx[0]);
            for (unsigned j=1;sides && j<p->count;++j)
                sides &= ctr_outside(g->verts+idx[j]);
            if (sides) continue;
        }
        if (kept!=i) g->polys[kept]=*p;
        ++kept;
    }
    g->n_polys=kept;
    return n-kept;
}
