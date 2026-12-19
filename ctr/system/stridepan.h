#pragma once
/* A benchmark run with L held selects the complete Tempo control. */
#if defined(CTR_STRIDEPAN_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_STRIDEPAN_ACTIVE 0
#elif defined(CTR_BENCHMARK)
extern int ctr_bench_reference;
#define CTR_STRIDEPAN_ACTIVE (!ctr_bench_reference)
#else
#define CTR_STRIDEPAN_ACTIVE 1
#endif
