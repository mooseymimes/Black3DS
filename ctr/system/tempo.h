#pragma once
/* Paired runs share one binary. Reference mode keeps Prism enabled. */
#if defined(CTR_TEMPO_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_TEMPO_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_TEMPO_COMPARE)
extern int ctr_bench_reference;
#define CTR_TEMPO_ACTIVE (!ctr_bench_reference)
#else
#define CTR_TEMPO_ACTIVE 1
#endif
