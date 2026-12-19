#pragma once
/* Glide's benchmark can select the complete Relay path on startup. */
#if defined(CTR_STRIDE_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_STRIDE_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_GLIDE_COMPARE)
extern int ctr_bench_reference;
#define CTR_STRIDE_ACTIVE (!ctr_bench_reference)
#else
#define CTR_STRIDE_ACTIVE 1
#endif
