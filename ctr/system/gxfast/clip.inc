/* A 4x3 position transform multiplied by a centered perspective or
 * orthographic projection needs only 16 of the usual 64 products. The
 * implicit position column is [0,0,0,1], so row 3 of the projection
 * contributes an exact integer after the fixed-point shift. */
static inline void ctr_clip_product(G3dMtxStack *st)
{
    const fx32 *m = st->pos.m, *p = st->proj.m;
    fx32 *c = st->clip.m;
    if ((m[3] | m[7] | m[11] | (m[15] ^ FX32_ONE) |
         p[1] | p[2] | p[3] | p[4] | p[6] | p[7] | p[8] | p[9]) != 0) {
        g3d_mtx_mul(&st->clip, &st->pos, &st->proj);
        return;
    }
    for (u32 i = 0; i < 16; i += 4) {
        c[i]   = (fx32)(((s64)m[i]   * p[0])  >> FX32_SHIFT);
        c[i+1] = (fx32)(((s64)m[i+1] * p[5])  >> FX32_SHIFT);
        c[i+2] = (fx32)(((s64)m[i+2] * p[10]) >> FX32_SHIFT);
        c[i+3] = (fx32)(((s64)m[i+2] * p[11]) >> FX32_SHIFT);
    }
    for (u32 i = 12; i < 16; ++i)
        c[i] = (fx32)((u32)c[i] + (u32)p[i]);
}
