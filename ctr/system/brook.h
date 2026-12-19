#pragma once
/* Keep the Crest2 I/O paths available for paired runs on one executable. */
#if defined(CTR_BROOK_REFERENCE)
#define CTR_BROOK_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_BROOK_COMPARE)
extern int ctr_bench_reference;
#define CTR_BROOK_ACTIVE (!ctr_bench_reference)
#else
#define CTR_BROOK_ACTIVE 1
#endif
