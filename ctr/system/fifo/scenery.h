#pragma once
#include "wide/measure.h"
#include "system/stridepan.h"
#if !defined(CTR_ATLAS_REFERENCE) && (defined(__3DS__) || defined(CTR_ATLAS_TEST))
#define CTR_ATLAS
#if defined(CTR_BENCHMARK) && defined(CTR_RIDGE_COMPARE)
extern int ctr_bench_reference;
#define CTR_ATLAS_ENABLED (!ctr_bench_reference)
#else
#define CTR_ATLAS_ENABLED 1
#endif
#endif

/* The GX arrays survive a swap. The next frame writes them monotonically
 * from zero. A record is valid only at its old offset and only for the
 * immediately following swap. Never retain pointers into growable arrays. */
enum { CTR_SCENERY_SPANS=96, CTR_SCENERY_FACES=8192 };
enum { CTR_KEEP_POSITION=1, CTR_KEEP_MATERIAL=2 };
#ifdef CTR_ATLAS
typedef struct { s32 lo[4],hi[4],near_w; } CtrPanBox;
#endif
typedef struct {
    const struct CtrMesh *mesh;
    u32 generation,base,count,first,polys,idx,indices;
    u32 attr,texture,palette;
    fx32 shift[4],bounds[6],uv[8];
    fx32 stored[4],min_near,min_far;
    s64 depth_sum;
    CtrViewStats view;
    u8 transformed,measured,classified,hidden,omitted;
    u8 interior,safe,deferred,summary;
#ifdef CTR_ATLAS
    /* Offsets are into the original GX stream, never into growable memory. */
    CtrPanBox projected;
    s32 pending_s,pending_t;
    u32 visible,slot,triangles;
    u8 cached,all,draw,groups,movable,object;
#endif
} CtrScenery;
static struct {
    CtrScenery span[CTR_SCENERY_SPANS];
    u8 reject[CTR_SCENERY_FACES];
    u32 n,valid;
#ifdef CTR_ATLAS
    u8 visible_pan[CTR_SCENERY_SPANS];
    u32 pan_count,pan_mask;
#endif
} ctr_scenery;

#ifdef __3DS__
extern unsigned ctr_drift_mono,ctr_drift_checks,ctr_drift_groups,ctr_drift_total;
#else
static unsigned ctr_drift_mono,ctr_drift_checks,ctr_drift_groups,ctr_drift_total;
#endif

#if defined(CTR_ATLAS) && (defined(__3DS__) || defined(CTR_OBJECT_TEST))
/* Static lists drawn from object-space buffers, see object.inc. */
#define CTR_OBJECT
enum { CTR_OBJECT_OFF, CTR_OBJECT_LIVE, CTR_OBJECT_MIN=24 };
typedef struct {
    fx32 clip[16],tex[4];
    s64 origin[2];
    unsigned colors,arena;
    const struct CtrMesh *mesh;
    float row[20];
    CtrViewStats view;
    u8 textured,placed,viewed,outside;
} CtrObject;
static struct {
    CtrObject item[CTR_SCENERY_SPANS];
    /* allow: the previous swap could draw resident lists directly.
     * arena: the decoder arena's generation, part of every GPU key. */
    unsigned n,allow,arena,swap;
} ctr_object;
#define CTR_OBJECTS (ctr_object.n)
static int ctr_object_stage(G3dGeom *);
static void ctr_object_insert(G3dGeom *);
#endif

#ifdef CTR_ATLAS
/* Every list owns its original, nonoverlapping polygon interval. A record
 * contains the relative GX index offset and a low bit for the fourth corner.
 * The second array stores ready-to-submit indices for the resident tail. */
static u16 ctr_atlas_faces[CTR_SCENERY_FACES];
static u16 ctr_atlas_elements[PICA_VERTICES];
#ifndef __3DS__
static unsigned ctr_atlas_runs,ctr_atlas_reused,ctr_atlas_copied;
static unsigned ctr_glide_hidden;
#endif
static u32 ctr_atlas_compact(CtrScenery *,G3dGeom *,u32,u32,u32 *,u32 *);
static void ctr_pan_restore(CtrScenery *,G3dVertex *);
static void ctr_pan_materialize(const G3dGeom *,const G3dPoly *);
#endif

static void ctr_scenery_restore(void);
static int ctr_scenery_view(const G3dGeom *g,int direct);

static void ctr_scenery_finish(int retained)
{
    /* The software eye pass edits positions in place. Never carry that
     * layout, an incomplete draw or an empty swap into the next frame. */
    ctr_scenery.valid=retained ? ctr_scenery.n : 0;
    ctr_scenery.n=0;
#ifdef CTR_OBJECT
    ctr_object.n=0;
    ++ctr_object.swap;
    if (!retained) ctr_object.allow=0;
#endif
#ifdef CTR_ATLAS
    ctr_scenery.pan_count=ctr_scenery.pan_mask=0;
#endif
}
