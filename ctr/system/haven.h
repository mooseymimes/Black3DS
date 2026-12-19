#pragma once
/* Hold L in the original Haven benchmark to keep the complete Brook path. */
#if defined(CTR_HAVEN_REFERENCE)
#define CTR_HAVEN_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_HAVEN_COMPARE)
extern int ctr_bench_reference;
#define CTR_HAVEN_ACTIVE (!ctr_bench_reference)
#else
#define CTR_HAVEN_ACTIVE 1
#endif
