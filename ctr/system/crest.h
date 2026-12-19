#pragma once
#if defined(CTR_CREST_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_CREST_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_CREST_COMPARE)
extern int ctr_bench_reference;
#define CTR_CREST_ACTIVE (!ctr_bench_reference)
#else
#define CTR_CREST_ACTIVE 1
#endif
