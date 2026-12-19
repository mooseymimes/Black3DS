#pragma once
#include "system/stride.h"

/* Compare aligned GX command lists and VRAM pages. The ARM11 paths
 * check all words and leave the block count nonzero on a difference,
 * including the final block. No loads cross either input boundary. */
static int ctr_words_equal(const u32 *a,const u32 *b,u32 count)
{
#if defined(__arm__) && !defined(__thumb__)
    u32 blocks=count>>2;
#define CTR_MESH_CHECK4(first) \
            "ldmia %0!, {r2-r5}\n\t" \
            "ldmia %1!, {r6-r9}\n\t" \
            first " r2, r6\n\t" \
            "cmpeq r3, r7\n\t" \
            "cmpeq r4, r8\n\t" \
            "cmpeq r5, r9\n\t"
    /* Stream a cache line from each copy at a time. The second load pair
     * preserves flags from the first four comparisons. Leave at least
     * 64 bytes for the ordinary loop so both prefetches stay in range. */
    if (CTR_STRIDE_ACTIVE && blocks>=6) {
        u32 pairs=(blocks-4)>>1;
        blocks-=pairs*2;
        __asm__ volatile(
            "1: pld [%0, #64]\n\t"
            "pld [%1, #64]\n\t"
            CTR_MESH_CHECK4("cmp")
            CTR_MESH_CHECK4("cmpeq")
            "bne 2f\n\t"
            "subs %2, %2, #1\n\t"
            "bne 1b\n\t"
            "2:"
            : "+&r"(a), "+&r"(b), "+&r"(pairs)
            :
            : "r2","r3","r4","r5","r6","r7","r8","r9","cc","memory");
        if (pairs) return 0;
    }
    if (blocks) {
        __asm__ volatile(
            "1: " CTR_MESH_CHECK4("cmp")
            "bne 2f\n\t"
            "subs %2, %2, #1\n\t"
            "bne 1b\n\t"
            "2:"
            : "+&r"(a), "+&r"(b), "+&r"(blocks)
            :
            : "r2","r3","r4","r5","r6","r7","r8","r9","cc","memory");
        if (blocks) return 0;
    }
#undef CTR_MESH_CHECK4
    for (u32 i=0;i<(count&3);++i)
        if (a[i]!=b[i]) return 0;
    return 1;
#else
    return !memcmp(a,b,count*sizeof(*a));
#endif
}
