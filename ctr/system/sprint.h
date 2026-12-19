#pragma once
/* A single binary includes the Cadence control for paired measurements. */
#if defined(CTR_SPRINT_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_SPRINT_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_SPRINT_COMPARE)
extern int ctr_bench_reference;
#define CTR_SPRINT_ACTIVE (!ctr_bench_reference)
#else
#define CTR_SPRINT_ACTIVE 1
#endif
