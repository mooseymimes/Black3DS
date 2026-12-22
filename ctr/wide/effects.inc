/* GX normally labels perspective vertices 1 and flat UI 0. A screen
 * particle is a third case. It can cross the old DS edges, but never
 * contributes to focus, scene detection, lighting or stereo disparity. */
static void ctr_tag_particles(G3dGeom *g, unsigned start)
{
    for (unsigned i=start; i<g->n_verts; ++i)
        if (!g->verts[i].ctr_perspective) g->verts[i].ctr_perspective=2;
}

/* Weather sheets repeat in S. Extrapolate the two complete UV rows in
 * clip space so scrolling, rotation and texel density in the original
 * picture survive. Cover 32 extra pixels, three of stereo and one of
 * fixed point rounding on either side. */
static void ctr_extend_sheet(G3dVertex *v)
{
    if (v[0].w<=0) return;
    for (int i=0;i<4;++i) {
        if (v[i].w!=v[0].w || v[i].ctr_perspective!=1) return;
        s64 x=i<2 ? -(s64)v[i].x : v[i].x;
        if (x*128 < 126LL*v[i].w || x*128 > 130LL*v[i].w || x>0x60000000) return;
    }
    for (int i=0;i<2;++i) {
        G3dVertex *a=v+i, *b=v+3-i;
        s64 dx=((s64)b->x-a->x)*36/256;
        s64 ds=((s64)b->s-a->s)*36/256;
        s64 dt=((s64)b->t-a->t)*36/256;
        a->x-=dx; b->x+=dx;
        a->s-=ds; b->s+=ds;
        a->t-=dt; b->t+=dt;
    }
}

/* Nuvema's bird scene ends with a perspective shaft of sunlight.
 * Continue the clamped edge beyond the left border in model space.
 * Extrapolating W and S with XYZ keeps the animated flare in place. */
static inline void ctr_extend_sunlight(G3dGeom *g)
{
    if (!g->n_polys || g->n_idx<4 || g->n_verts<4) return;
    const G3dPoly *p=g->polys+g->n_polys-1;
    if (p->count!=4 || p->first!=g->n_idx-4 || p->teximage>>16!=0x19ba ||
        (p->attr & ~0x001f0000u)!=0x02008081u) return;
    G3dVertex *v=g->verts+g->n_verts-4;
    for (unsigned i=0;i<4;++i) {
        if (g->idx[p->first+i]!=g->n_verts-4+i || v[i].ctr_perspective!=1 ||
            v[i].s!=((i==1 || i==2) ? 1024 : 0) || v[i].t!=(i<2 ? 1024 : -1024) ||
            v[i].w<=0 || v[i].w>0x3fffffff ||
            v[i].x>0x3fffffff || v[i].x< -0x3fffffff ||
            v[i].y>0x3fffffff || v[i].y< -0x3fffffff ||
            v[i].z>0x3fffffff || v[i].z< -0x3fffffff) return;
    }
    for (unsigned i=0;i<2;++i) {
        G3dVertex *a=&v[3*i], *b=&v[1+i];
        a->x+=(a->x-b->x)/2;
        a->y+=(a->y-b->y)/2;
        a->z+=(a->z-b->z)/2;
        a->w+=(a->w-b->w)/2;
        a->s=-512;
    }
}

#ifdef __3DS__
/* Record vertex offsets, never pointers into the growable GX list.
 * FreeNodeHeap is the game's symbol for the SPL particle draw call. */
struct VramHeapHead;
void __real_SPL_EMITTER_FreeNodeHeap(struct VramHeapHead *,u32);
void __wrap_SPL_EMITTER_FreeNodeHeap(struct VramHeapHead *heap,u32 param)
{
    unsigned start=g_hw.geom.n_verts;
    __real_SPL_EMITTER_FreeNodeHeap(heap,param);
    if (eidos3ds_wide && (bw_overlay_is_loaded(94) || bw_overlay_is_loaded(21)))
        ctr_tag_particles(&g_hw.geom,start);
}

static unsigned ctr_sheet_first[2],ctr_sheet_count;
void __real_ov021_FIELD_3DBG_DrawBillboard(void *);
void __wrap_ov021_FIELD_3DBG_DrawBillboard(void *billboard)
{
    unsigned start=g_hw.geom.n_verts;
    __real_ov021_FIELD_3DBG_DrawBillboard(billboard);
    if (g_hw.geom.n_verts==start+4 && ctr_sheet_count<2 && g_hw.geom.n_polys &&
        (g_hw.geom.polys[g_hw.geom.n_polys-1].teximage&0x10000u))
        ctr_sheet_first[ctr_sheet_count++]=start;
}

static void ctr_weather_swap(int wide)
{
    if (wide) for (unsigned i=0;i<ctr_sheet_count;++i) {
        unsigned start=ctr_sheet_first[i];
        if (start+4<=g_hw.geom.n_verts) ctr_extend_sheet(g_hw.geom.verts+start);
    }
    if (wide && bw_overlay_is_loaded(65)) ctr_extend_sunlight(&g_hw.geom);
    ctr_sheet_count=0;
}
#endif
