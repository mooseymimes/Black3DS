#ifndef CTR_MAPFAST_OPTIONS
#define CTR_MAPFAST_OPTIONS

/* Keep both paths in benchmark builds so the same binary can run either
 * route. Release and reference builds have no dynamic test. */
#if defined(CTR_MAP_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_MAP_ACTIVE 0
#elif defined(CTR_BENCHMARK) && defined(CTR_RIDGE_COMPARE)
extern int ctr_bench_reference;
#define CTR_MAP_ACTIVE (!ctr_bench_reference)
#else
#define CTR_MAP_ACTIVE 1
#endif

#if defined(CTR_VISTA_REFERENCE)
#define CTR_VISTA_ACTIVE 0
#elif defined(CTR_BENCHMARK) && defined(CTR_ATLAS_COMPARE)
extern int ctr_bench_reference;
#define CTR_VISTA_ACTIVE (CTR_MAP_ACTIVE && !ctr_bench_reference)
#else
#define CTR_VISTA_ACTIVE CTR_MAP_ACTIVE
#endif

/* Descriptors are live for one synchronous render-object call only. */
typedef struct {
    unsigned args[6];
    const void *list;
    unsigned bytes;
} CtrMapShape;

#if (defined(__3DS__) || defined(CTR_NATIVE_MAP_TEST)) && !defined(CTR_NATIVE_MAP_REFERENCE) && !defined(CTR_MESH_REFERENCE)
#define CTR_NATIVE_MAP
#include "system/stride.h"
#define CTR_NATIVE_MAP_ACTIVE (CTR_VISTA_ACTIVE && CTR_STRIDE_ACTIVE)
unsigned ctr_map_try_run(const CtrMapShape *draw, unsigned count);
unsigned ctr_map_native_run(const CtrMapShape *draw, unsigned count);
#endif

int ctr_map_command(unsigned cmd, const void *params, unsigned words);
void g3d_hw_fifo_send(const void *src, unsigned bytes);
#endif
