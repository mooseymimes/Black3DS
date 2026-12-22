/* Direct views still need the CPU clip positions for convergence, culling
 * and software effects. Keep the exact GX pose at submission so an opaque
 * draw can instead bind its original object vertices after sorting. Unlike
 * the feedback prefix these draws can coexist with rigid scenery. */
static struct {
    CtrSkin draw[CTR_SKIN_DRAWS];
    G3dMtx clip[CTR_SKIN_MATRICES];
    struct {
        const CtrMesh *mesh;
        u32 base;
        float du,dv;
    } gpu[CTR_SKIN_DRAWS];
    u32 n,matrices,uploaded,old;
} ctr_joint;

static int ctr_joint_candidate(const G3dGx *gx,const CtrMesh *m)
{
    const u32 attributes=CTR_MESH_RGB|CTR_MESH_ST;
    return CTR_PRISM_ACTIVE && !m->lighting && m->count>=24 &&
        m->count<=4*m->polygons && ctr_joint.n<CTR_SKIN_DRAWS &&
        (m->points->flags&attributes)==attributes && !(gx->teximage>>30) &&
        (gx->poly_attr_pending&0x1f003fu)==0x1f0000u &&
        gx->out==&g_hw.geom && !ctr_skin.n && !ctr_skin_capture() &&
        pica_skin_available();
}

static u32 ctr_joint_mag(s32 n)
{
    return n<0 ? 0u-(u32)n : (u32)n;
}

/* Float24 has 17 significant bits including the leading bit. Bound the
 * sum of the magnitudes of all four Q24 products in one dot product and
 * count the guaranteed shared low zero bits. This proves every intermediate
 * is exact regardless of addition order. The shader floors before scaling.
 * Any uncertain pose stays on the ordinary clip-space gatherer. */
static int ctr_joint_exact(const fx32 *c,u32 xyz)
{
    const u32 a=ctr_joint_mag(c[0]), b=ctr_joint_mag(c[4]);
    const u32 d=ctr_joint_mag(c[8]), t=ctr_joint_mag(c[12]);
    if ((a|b|d|t)>=0x20000u) return 0;
    const u64 sum=(u64)xyz*(a+b+d)+((u64)t<<12);
    if (sum>=((u64)0x800000<<12)) return 0;
    const unsigned bits=__builtin_ctz(xyz|0x10000u)+__builtin_ctz(a|b|d|0x20000u);
    const unsigned offset=12+__builtin_ctz(t|0x20000u);
    return (sum>>(bits<offset ? bits : offset))<0x20000u;
}

static void ctr_joint_record(const CtrMesh *m,u32 base,const G3dMtx *entry,
                             const G3dMtx *clips)
{
    const u32 initial=!m->points->slot;
    const u32 count=initial+__builtin_popcount(m->slots);
    if (!count || count>CTR_SKIN_PALETTE || count>CTR_SKIN_MATRICES-ctr_joint.matrices)
        return;
    CtrSkin *d=ctr_joint.draw+ctr_joint.n;
    G3dMtx *pose=ctr_joint.clip+ctr_joint.matrices;
    if (initial) {
        d->map[0]=0;
        pose[0]=*entry;
    }
    u32 next=initial;
    for (u32 mask=m->slots;mask;mask&=mask-1) {
        const u32 slot=__builtin_ctz(mask);
        d->map[slot+1]=next;
        pose[next++]=clips[slot];
    }
    const s64 depth=(s64)pose[0].m[14]-pose[0].m[15];
    if (depth<=-0x20000 || depth>=0x20000) return;
    for (u32 n=0;n<count;++n) {
        const fx32 *c=pose[n].m;
        if (c[2]!=c[3] || c[6]!=c[7] || c[10]!=c[11] ||
            (s64)c[14]-c[15]!=depth) return;
    }
    u32 xyz[CTR_SKIN_PALETTE]={0};
    for (u32 j=0;j<m->count;++j) {
        const CtrPoint *p=m->points+j;
        xyz[d->map[p->slot]]|=ctr_joint_mag(p->x)|ctr_joint_mag(p->y)|ctr_joint_mag(p->z);
    }
    for (u32 n=0;n<count;++n) {
        const fx32 *c=pose[n].m;
        if (xyz[n]>=0x20000u || !ctr_joint_exact(c,xyz[n]) ||
            !ctr_joint_exact(c+1,xyz[n]) || !ctr_joint_exact(c+3,xyz[n])) return;
    }
    d->mesh=m;
    d->first=base;
    d->matrix=ctr_joint.matrices;
    d->count=count;
    d->depth=(s32)depth;
    ++ctr_joint.n;
    ctr_joint.matrices+=count;
}

static int ctr_joint_begin(void)
{
    static int last_mono;
    ctr_joint.old=last_mono==pica_mono_stream ? ctr_joint.uploaded : 0;
    last_mono=pica_mono_stream;
    ctr_joint.uploaded=0;
    return ctr_joint.n && !ctr_skin.n;
}

/* The per-frame cursor advances monotonically. A matching mesh at the
 * identical offset has not been touched by an earlier dynamic draw. The
 * full dynamic range is flushed at submission, even on a cache hit. */
static int ctr_joint_stage(const G3dGeom *g,u32 *at,PicaVertex *buffer,
                           u16 *indices,unsigned *used,unsigned *end,float du,float dv)
{
    const G3dPoly *p=g->polys+*at;
    const u32 base=g->idx[p->first];
    u32 i=0;
    while (i<ctr_joint.n && ctr_joint.draw[i].first!=base) ++i;
    if (i==ctr_joint.n || ctr_joint.uploaded>=CTR_SKIN_DRAWS) return 0;
    const CtrSkin *d=ctr_joint.draw+i;
    const CtrMesh *m=d->mesh;
    if (m->polygons>g->n_polys-*at || m->count>PICA_CORNERS-*used) return 0;
    /* Require a complete run. A removed face or a material split returns
     * to ordinary staging without advancing either output cursor. */
    unsigned e=*end;
    for (u32 j=0;j<m->polygons;++j) {
        const G3dPoly *q=p+j;
        if (q->attr!=p->attr || q->teximage!=p->teximage ||
            q->pltt_base!=p->pltt_base || q->count-3u>1u) return 0;
        const u32 *src=g->idx+q->first;
        for (u32 k=0;k<q->count;++k) {
            if (src[k]-base>=m->count) return 0;
            if (k==3) {
                indices[e]=indices[e-3]; indices[e+1]=indices[e-1]; e+=2;
            }
            indices[e++]=*used+(src[k]-base);
        }
    }
    const u32 slot=ctr_joint.uploaded++;
    const int hit=slot<ctr_joint.old && ctr_joint.gpu[slot].mesh==m &&
        ctr_joint.gpu[slot].base==*used && ctr_joint.gpu[slot].du==du &&
        ctr_joint.gpu[slot].dv==dv;
    if (!hit) {
        for (u32 j=0;j<m->count;++j) {
            const CtrPoint *v=m->points+j;
            const float row=3*d->map[v->slot];
            pica_store(buffer,*used+j,(PicaVertex){
                v->x*(1.f/4096),v->y*(1.f/4096),v->z*(1.f/4096),pica_mono_stream ? row : 1.f,
                v->s*du,1.f-v->t*dv,row,v->r,v->g,v->b,31});
        }
        ctr_joint.gpu[slot].mesh=m;
        ctr_joint.gpu[slot].base=*used;
        ctr_joint.gpu[slot].du=du;
        ctr_joint.gpu[slot].dv=dv;
    }
    if (ctr_collect) {
        ctr_skin_points+=m->count;
        if (hit) ctr_skin_reused+=m->count;
    }
    *used+=m->count;
    *end=e;
    *at+=m->polygons;
    return i+1;
}

static int ctr_joint_bind(int id)
{
    const CtrSkin *d=ctr_joint.draw+id-1;
    return pica_skin_batch((const int *)ctr_joint.clip[d->matrix].m,d->count,d->depth);
}
