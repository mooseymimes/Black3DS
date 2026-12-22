/* After GX sorting, contiguous effects can differ in polygon ID or
 * vertex alpha and still have identical raster state. Keep their order
 * and index stream intact. Build this draw list once for both eyes. */
static unsigned battle_translated,battle_fused,battle_pending,battle_unused;
static unsigned battle_index_kept,battle_index_total,battle_shared,battle_vertex_kept,battle_vertex_late;
static unsigned field_shared;

/* Build ordinary-size battles in CPU memory. The GPU's linear index
 * stream then stays clean across skipped swaps and repeated topology.
 * A larger effect uses the original direct writer for the entire frame. */
#include "pica/prism_words.h"
enum { BATTLE_INDICES=6*384 };
static struct {
    unsigned short cpu[BATTLE_INDICES] __attribute__((aligned(4)));
    unsigned active,live;
} battle_elements;

unsigned short *pica_battle_indices(unsigned short *normal,unsigned polygons)
{
    battle_elements.active=polygons<=BATTLE_INDICES/6;
    return battle_elements.active ? battle_elements.cpu : normal;
}

/* Compare only with the last *committed* stream. Cells from a discarded
 * frame are never considered resident. Publish the changed suffix once,
 * preserving the long, frequently static floor and background prefix. */
static unsigned battle_commit_indices(unsigned short *gpu,unsigned count)
{
    unsigned n=count<battle_elements.live ? count : battle_elements.live,first=0;
    const unsigned short *src=battle_elements.cpu;
    /* Nearly all streams repeat unchanged. Compare the aligned part
     * in a single pass instead of walking a series of small blocks.
     * A changed stream still finds the exact first changed index. */
    if (n>=64 && !((uintptr_t)gpu&3u) && ctr_prism_equal(gpu,src,(n&~1u)*2))
        first=n&~1u;
    else while (n-first>=64 && !memcmp(gpu+first,src+first,128)) first+=64;
    while (first<n && gpu[first]==src[first]) ++first;
    if (first<count) memcpy(gpu+first,src+first,(count-first)*sizeof *src);
    if (ctr_collect) { battle_index_kept+=first; battle_index_total+=count; }
    battle_elements.live=count;
    return first;
}

/* The same storage serves a battle or a field. An unusually long list
 * falls back to the per-eye state comparisons without splitting a draw. */
enum { STEREO_DRAWS=384, STEREO_SHIFT=1, STEREO_SCROLL=2, STEREO_TEX=4, STEREO_SAME=8 };
typedef struct {
    unsigned char slot,changes,material,faces;
    unsigned short depth;
} StereoRaster;
static StereoRaster stereo_raster[STEREO_DRAWS];
static int stereo_plan;
/* Keep a certificate only for dynamic vertices already flushed to the
 * GPU. A dropped stage can shorten it but never extend it. A failed or
 * non-battle stage never signs off and invalidates it completely. */
static struct { unsigned previous,clean,active; } battle_prefix;

static unsigned battle_flush_start(unsigned used,unsigned fallback)
{
    if (!battle_prefix.active) return fallback;
    const unsigned first=battle_prefix.clean<used ? battle_prefix.clean : used;
    battle_prefix.clean=used;
    return first;
}

static void battle_discard_list(void)
{
    if (ctr_collect) battle_unused+=battle_pending;
    battle_pending=0;
    stereo_plan=0;
    battle_prefix.previous=battle_prefix.clean;
    battle_prefix.clean=battle_prefix.active=0;
    /* A non-battle stage may have overwritten linear RAM even if its
     * swap was never displayed. Revalidate from scratch on re-entry. */
    if (!battle_elements.active) battle_elements.live=0;
    battle_elements.active=0;
}

static inline int battle_same_surface(const PicaBatch *a,const PicaBatch *b)
{
    if (a->first+a->count!=b->first || a->tex!=b->tex || a->wrap!=b->wrap ||
        a->cropped!=b->cropped || a->normal!=b->normal || a->key!=b->key) return 0;
    /* These are exactly the GX attributes used for culling, depth
     * comparison and depth writes in draw_view. */
    if ((a->attr^b->attr)&0x40c0u) return 0;
    const int aw=((a->attr>>16)&31)==31 || (a->attr&(1u<<11));
    const int bw=((b->attr>>16)&31)==31 || (b->attr&(1u<<11));
    return aw==bw;
}

void pica_battle_end(unsigned translated,unsigned kept,unsigned deferred,unsigned prefix)
{
    if (ctr_collect) {
        battle_translated+=translated;
        battle_vertex_kept+=kept;
        battle_vertex_late+=deferred;
    }
    /* A swap can be superseded before anyone needs its pixels. The
     * unmerged batches and their uniform snapshots remain authoritative
     * for a later readback, even after an opaque master fade. */
    battle_prefix.active=1;
    battle_prefix.clean=prefix<battle_prefix.previous ? prefix : battle_prefix.previous;
    battle_pending=scene.n>1 ? scene.n : 0;
}

static void stereo_prepare_draw(void);

static void battle_prepare_draw(void)
{
    if (!battle_pending) return;
    battle_pending=0;
    /* Preserve every bone palette boundary, but allow neighboring
     * particle draws on either side of it to fuse. Identity transforms
     * can join ordinary draws. Keep a rigid record for the combined draw
     * so pending high-end vertex writes still get flushed. */
    static const C3D_FVec zero;
    unsigned size=0,next=0,nfixed=0,pose=0;
    int previous_fixed=0,previous_skin=0;
    for (unsigned i=0;i<scene.n;i++) {
        const int fixed=next<rigid.draws && rigid.batch[next]==i;
        const int skinned=pose<skin.draws && skin.draw[pose].batch==i;
        const PicaBatch *b=scene.batch+i;
        int merge=size && !previous_skin && !skinned && battle_same_surface(scene.batch+size-1,b);
        if (merge && (fixed || previous_fixed)) {
            merge=!memcmp(previous_fixed ? rigid.offset+nfixed-1 : &zero,
                          fixed ? rigid.offset+next : &zero,sizeof zero) &&
                  !memcmp(previous_fixed ? rigid.scroll+nfixed-1 : &zero,
                          fixed ? rigid.scroll+next : &zero,sizeof zero);
        }
        if (fixed && (!merge || !previous_fixed)) {
            rigid.batch[nfixed]=size-merge;
            if (nfixed!=next) {
                rigid.offset[nfixed]=rigid.offset[next];
                rigid.scroll[nfixed]=rigid.scroll[next];
            }
            ++nfixed;
        }
        next+=fixed;
        if (merge) {
            scene.batch[size-1].count+=b->count;
            previous_fixed|=fixed;
            continue;
        }
        if (skinned) skin.draw[pose++].batch=size;
        previous_skin=skinned;
        previous_fixed=fixed;
        if (size!=i) scene.batch[size]=*b;
        ++size;
    }
    if (ctr_collect) battle_fused+=scene.n-size;
    scene.n=size;
    rigid.draws=nfixed;
    stereo_prepare_draw();
}

static void stereo_prepare_draw(void)
{
    if (scene.height!=384 || scene.packed || !scene.n || scene.n>STEREO_DRAWS || stereo_plan) return;
    /* Both eyes apply the same transitions in the same order. Compare
     * actual shader constants once. The eye sign, projection and scissor
     * origin still belong to the individual viewport. */
    static const C3D_FVec zero;
    const C3D_FVec *delta=&zero,*uv=&zero;
    const C3D_Tex *texture=NULL;
    unsigned wrap=0,next=0,last=~0u;
    for (unsigned i=0;i<scene.n;i++) {
        const PicaBatch *b=scene.batch+i;
        int fixed=next<rigid.draws && rigid.batch[next]==i;
        const C3D_FVec *d=fixed ? rigid.offset+next : &zero;
        const C3D_FVec *s=fixed ? rigid.scroll+next : &zero;
        StereoRaster *r=stereo_raster+i;
        r->slot=fixed ? ++next : 0;
        r->changes=0;
        if (d!=delta && memcmp(d,delta,sizeof *d)) r->changes|=STEREO_SHIFT;
        if (s!=uv && memcmp(s,uv,sizeof *s)) r->changes|=STEREO_SCROLL;
        delta=d; uv=s;
        if (b->tex && (b->tex!=texture || b->wrap!=wrap)) {
            r->changes|=STEREO_TEX;
            texture=b->tex; wrap=b->wrap;
        }
        r->material=(b->tex ? 1+(b->cropped==CTR_HAZE_BATCH) : 0)+(b->normal ? 2 : 0);
        r->faces=(b->attr>>6)&3;
        r->depth=(b->attr&(1u<<14)) | (((b->attr>>16)&31)==31 || (b->attr&(1u<<11)));
        /* Exact disjoint fields: depth bits 0/14, material 2..4, faces
         * 6..7, layer 16..31. Keep normal-map keys on the full path. */
        unsigned state=r->depth | (r->material<<2) | (r->faces<<6) | ((unsigned)b->cropped<<16);
        if (!b->normal && state==last) r->changes|=STEREO_SAME;
        last=state;
    }
    stereo_plan=1;
    if (ctr_collect) {
        if (battle_prefix.active) battle_shared+=scene.n;
        else field_shared+=scene.n;
    }
}
