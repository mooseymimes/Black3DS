#pragma once
/* Paired hardware and emulator tests retain Haven on the same executable. */
#if defined(CTR_CADENCE_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_CADENCE_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_CADENCE_COMPARE)
extern int ctr_bench_reference;
#define CTR_CADENCE_ACTIVE (!ctr_bench_reference)
#else
#define CTR_CADENCE_ACTIVE 1
#endif
