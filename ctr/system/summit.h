#pragma once
#if defined(CTR_SUMMIT_REFERENCE) || defined(BLACK3DS_GX_DEBUG) || defined(CTR_FIFO_REFERENCE)
#define CTR_SUMMIT_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_SUMMIT_COMPARE)
extern int ctr_bench_reference;
#define CTR_SUMMIT_ACTIVE (!ctr_bench_reference)
#else
#define CTR_SUMMIT_ACTIVE 1
#endif
