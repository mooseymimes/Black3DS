#pragma once
/* Keep Sprint available as a matched control in diagnostic builds. */
#if defined(CTR_PRISM_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_PRISM_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_PRISM_COMPARE)
extern int ctr_bench_reference;
#define CTR_PRISM_ACTIVE (!ctr_bench_reference)
#else
#define CTR_PRISM_ACTIVE 1
#endif
