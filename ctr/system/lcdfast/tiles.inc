/* Full rows dominate even with non-aligned scroll. Read each 4bpp row
 * as one word, flip once and keep zero as the transparent sentinel.
 * g2d_bg_row has already cleared the output and checked the tile bounds. */
static inline int ctr_tile4(const u8 *src, u16 *dst, u32 base, int flip)
{
    u32 pixels = bw_rd32(src);
    if (!pixels) return 0;
    if (flip) {
        pixels = __builtin_bswap32(pixels);
        pixels = ((pixels & 0xf0f0f0f0u) >> 4) | ((pixels & 0x0f0f0f0fu) << 4);
    }
    #pragma GCC unroll 8
    for (u32 i = 0; i < 8; ++i) {
        const u32 index = (pixels >> (4*i)) & 15;
        dst[i] = index ? base + index : 0;
    }
    return 1;
}
