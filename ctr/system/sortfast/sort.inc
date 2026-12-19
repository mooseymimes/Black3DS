typedef struct CtrSavedPoly {
    G3dPoly polygon;
    u32 ordinal;
} CtrSavedPoly;

#include "system/sortfast/translucent.inc"
#include "system/prism.h"

typedef struct CtrProjected {
    u32 tag;
    s32 y, x;
} CtrProjected;

/* ARM11 lacks integer divide. Reuse one reciprocal for both coordinates
 * and for neighbours on the same depth plane. floor((2^32-1)/w)
 * underestimates 2^32/w by at most one, so the high product is at most
 * one below the exact quotient. Correct before restoring the sign. */
static inline s32 ctr_sort_ratio(s32 numerator,u32 w,u32 reciprocal)
{
    u32 n=numerator<0 ? 0u-(u32)numerator : (u32)numerator;
    u32 q=(u32)(((u64)n*reciprocal)>>32);
    q+=n-q*w>=w;
    return (s32)(numerator<0 ? 0u-q : q);
}

static inline void ctr_project_sort(CtrProjected *out, const G3dVertex *v)
{
    const s32 w = v->w > 0 ? v->w : 1;
    const s32 x = v->x, y = v->y;
    /* In the common clip range both products fit in a signed word. Keep
     * C's truncation toward zero, including coordinates behind the eye. */
    if (((((u32)x + 0x1000000u) | ((u32)y + 0x1000000u)) >> 25) == 0) {
        if (w == 4096) {
            out->y = 96 - (y * 96) / 4096;
            out->x = 128 + (x * 128) / 4096;
        } else if (CTR_PRISM_ACTIVE) {
            static struct { u32 w,reciprocal; } plane[8];
            const unsigned slot=((u32)w*0x9e3779b9u)>>29;
            if (plane[slot].w!=(u32)w) {
                plane[slot].w=(u32)w;
                plane[slot].reciprocal=0xffffffffu/(u32)w;
            }
            const u32 inverse=plane[slot].reciprocal;
            out->y=96-ctr_sort_ratio(y*96,w,inverse);
            out->x=(s32)(128u+(u32)ctr_sort_ratio(x*128,w,inverse));
        } else {
            out->y = 96 - (y * 96) / w;
            out->x = (s32)(128u + (u32)((x * 128) / w));
        }
    } else {
        out->y = (s32)(96 - ((s64)y * 96) / w);
        out->x = (s32)(128 + ((s64)x * 128) / w);
    }
}

/* Strips share two vertices with the following polygon. This tiny table
 * lives for a single sort and compares the full vertex index on every hit. */
static int ctr_polygon_keys(const G3dGeom *g, const CtrSavedPoly *saved,
                            SortKey *keys, u32 n)
{
    CtrProjected recent[8] = {0};
    int ordered = 1;
    for (u32 i = 0; i < n; ++i) {
        const G3dPoly *p = &saved[i].polygon;
        s32 ymin = 0x7fffffff, xmin = 0x7fffffff;
        for (u32 j = 0; j < p->count && j < 4; ++j) {
            u32 idx = g->idx[p->first + j];
            CtrProjected *v = &recent[idx & 7u];
            if (v->tag != idx + 1) {
                ctr_project_sort(v, &g->verts[idx]);
                v->tag = idx + 1;
            }
            if (v->y < ymin || (v->y == ymin && v->x < xmin)) {
                ymin = v->y;
                xmin = v->x;
            }
        }
        /* Indices refer to the translucent subsequence, which retains
         * the original submission order for ties. */
        keys[i] = (SortKey){i, ymin, xmin};
        if (i && key_before(&keys[i], &keys[i-1])) ordered = 0;
    }
    return ordered;
}

void g3d_geom_sort(G3dGeom *g, int manual)
{
    /* One geometry stream on 3DS. Grow only for translucent polygons.
     * Until allocation succeeds nothing in the submitted list is moved. */
    static CtrSavedPoly *saved;
    static u32 capacity;
    if (!g || g->n_polys < 2) return;
    G3dPoly *poly = g->polys;
    u32 n = 0;
    for (u32 i = 0; i < g->n_polys; ++i) {
        if (!ctr_translucent(&poly[i])) continue;
        if (n == capacity) {
            const size_t stride = sizeof(*saved) + 2 * sizeof(SortKey);
            if (capacity > ((size_t)-1) / stride / 2u || capacity > 0x7fffffffu) return;
            /* Even a fully translucent scene stays within the old
             * 68-byte-per-polygon allocation after rounding. */
            u32 cap = capacity >= 64u ? capacity + capacity / 4u :
                      capacity ? capacity * 2u : 32u;
            CtrSavedPoly *ptr = realloc(saved, cap * stride);
            if (!ptr) return;
            saved = ptr;
            capacity = cap;
        }
        saved[n].polygon = poly[i];
        saved[n++].ordinal = i;
    }
    if (!n) return;

    /* Most title frames already end in the entire translucent run. Never
     * copy an opaque prefix. For interleaved lists, move each gap once. */
    const u32 split = g->n_polys - n;
    int moved = saved[0].ordinal != split;
    if (moved) {
        for (u32 i = 0; i < n; ++i) {
            u32 begin = saved[i].ordinal + 1;
            u32 end = i + 1 < n ? saved[i+1].ordinal : g->n_polys;
            if (end > begin)
                memmove(poly + begin - (i+1), poly + begin, (end-begin) * sizeof(*poly));
        }
    }
    SortKey *keys = (SortKey *)(saved + capacity);
    if (manual || n == 1 || ctr_polygon_keys(g, saved, keys, n)) {
        if (moved)
            for (u32 i = 0; i < n; ++i) poly[split+i] = saved[i].polygon;
        return;
    }
    sort_keys(keys, keys + capacity, n);
    for (u32 i = 0; i < n; ++i)
        poly[split+i] = saved[keys[i].index].polygon;
}
