#ifndef CTR_BLOCK_OPTS_H
#define CTR_BLOCK_OPTS_H
#if defined(CTR_BLOCK_REFERENCE) || defined(CTR_FIFO_REFERENCE) || defined(BLACK3DS_GX_DEBUG)
#define CTR_BLOCK_ACTIVE 0
#elif defined(CTR_BENCHMARK) && defined(CTR_ATLAS_COMPARE)
extern int ctr_bench_reference;
#define CTR_BLOCK_ACTIVE (!ctr_bench_reference)
#else
#define CTR_BLOCK_ACTIVE 1
#endif
int ctr_block_packet_ready(void);
#endif
