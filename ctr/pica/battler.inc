/* MCSS_Draw computes clip W in the same perspective camera as the battle
 * platforms, then divides by it and draws the body as orthographic cells.
 * Remember W before that divide. MCSS_DrawShadow restores the perspective
 * matrix for the ground shadow, which already receives normal parallax. */
#include "overlay.h"

/* The outdoor battle floor maps just the second repeat of a 64px
 * gradient. Its far edge lands exactly at T=64. If the rasterizer
 * interpolates even slightly below that, repeat samples the darkest
 * row instead of the pale horizon. Use local T and clamp vertically.
 * Sky and cloud strips keep their real horizontal scrolling/repeat.
 * Only change a complete, recognized single-period material run. */
static int ctr_horizon_band(const G3dGeom *g, unsigned first, unsigned *floor_end)
{
    const G3dPoly *p=&g->polys[first];
    unsigned kind=p->teximage>>16;
    unsigned attr=p->attr & ~1u;
    int floor=kind==0x51b3 && attr==0x081f0080;
    int sky=(kind==0x11c3 || kind==0x31c3) && attr==0x081f0080;
    int cloud=kind==0x19c3 && (attr&0xffffff)==0x1f0080 && (attr>>24)>=59;
    if ((!floor && !sky && !cloud) ||
        !bw_overlay_is_loaded(93) || !bw_overlay_is_loaded(94)) return 0;
    int low=floor ? 64*16 : 0;
    int edge=0;
    unsigned i=first;
    for (;i<g->n_polys;++i) {
        const G3dPoly *q=&g->polys[i];
        if (q->teximage!=p->teximage || q->attr!=p->attr || q->pltt_base!=p->pltt_base) break;
        for (unsigned j=0;j<q->count;++j) {
            const G3dVertex *v=g->verts+g->idx[q->first+j];
            if (v->ctr_perspective!=1 || v->t<low || v->t>low+64*16) return 0;
            if (v->t==low) edge=1;
        }
    }
    if (!floor) return 1;
    if (!edge) return 0;
    /* A resident draw may split the validated run at a mesh boundary.
     * The later pieces still sample the same period even if they do not
     * contain the corner that touched the horizon. */
    *floor_end=i;
    return 2;
}

typedef struct CtrBattler {
    unsigned key;
    int w;
    float shift;
} CtrBattler;

/* A battle's BtlvMcssWork has fourteen slots including trainers. Reset
 * on entry to MCSS_Draw and after the swap, including skipped swaps. */
enum { CTR_BATTLERS = 14 };
static CtrBattler ctr_battlers[CTR_BATTLERS];
static unsigned ctr_battler_count, ctr_battler_ready;

void ctr_battler_reset(void)
{
    ctr_battler_count = ctr_battler_ready = 0;
}

/* The hook passes the byte texture address and the already shifted
 * TEXPLTT_BASE value, using the same format test as MCSS_DrawShadow. */
void ctr_battler_note(unsigned texture, unsigned palette, int proj_w)
{
    ctr_battler_ready = 0;
    if (texture >= 0x80000u || (texture & 7u) || palette > 0xffffu ||
        ctr_battler_count > CTR_BATTLERS) return;
    const unsigned key = (palette << 16) | (texture >> 3);
    for (unsigned i = 0; i < ctr_battler_count; ++i) {
        CtrBattler *b = &ctr_battlers[i];
        if (b->key != key) continue;
        /* Two actors sharing a material at different depths cannot be
         * distinguished by a polygon after the hardware sort. */
        if (b->w != proj_w) b->w = 0;
        return;
    }
    if (ctr_battler_count == CTR_BATTLERS) {
        ++ctr_battler_count;  /* Unexpected draw list, ignore this pass. */
        return;
    }
    ctr_battlers[ctr_battler_count++] = (CtrBattler){key, proj_w, 0};
}

/* A matched cell belongs to the full-width stage even in mono, at the
 * convergence plane or when actors share a texture at different depths.
 * Only a nonzero displacement needs the float vertex program. */
static int ctr_battler_begin(const G3dGeom *g, float focus, float gain, float lo, float hi, float pivot)
{
    ctr_battler_ready = 0;
    if (!ctr_battler_count || ctr_battler_count > CTR_BATTLERS ||
        !g || !g->n_polys ||
        !bw_overlay_is_loaded(93) || !bw_overlay_is_loaded(94)) return 0;
    ctr_battler_ready = ctr_battler_count;
    int shifted = 0;
    for (unsigned i = 0; i < ctr_battler_count; ++i) {
        CtrBattler *b = &ctr_battlers[i];
        if (b->w <= 0 || !(focus > 0 && gain > 0)) {
            b->shift = 0;
            continue;
        }
        /* Same signed clip displacement as clip.v.pica, divided by the
         * original W. All cells of this actor get exactly one depth. */
        float w = (float)b->w / 4096.0f;
        float dx = (pivot > 0 && w > pivot ? (focus + pivot) / w - 2.0f
                                         : focus / w - 1.0f) * gain;
        b->shift = dx > hi ? hi : dx < lo ? lo : dx;
        shifted |= b->shift != 0;
    }
    return shifted;
}

/* Only queried for orthographic batches. The MCSS cell emitter uses
 * quads, TEXCOORD generation, both repeat/flip bits and no lighting. */
static inline const CtrBattler *ctr_battler_find(const G3dPoly *p)
{
    if (p->count != 4 || (p->teximage & 0xc00f0000u) != 0x400f0000u ||
        (p->attr & 0xffffu) != 0xc0u || p->pltt_base > 0xffffu) return 0;
    const unsigned key = (p->pltt_base << 16) | (p->teximage & 0xffffu);
    for (unsigned i = 0; i < ctr_battler_ready; ++i)
        if (ctr_battlers[i].key == key) return &ctr_battlers[i];
    return 0;
}
