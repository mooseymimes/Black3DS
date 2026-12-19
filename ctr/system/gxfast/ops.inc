/* Black3DS ARM11 display list helpers. Keep the full signed product and
 * truncate only once per dot product, exactly as in g3d_mtx_mul(). */
static inline fx32 ctr_dot3(fx32 a, fx32 b, fx32 c, fx32 x, fx32 y, fx32 z)
{
    return (fx32)(((s64)a * x + (s64)b * y + (s64)c * z) >> FX32_SHIFT);
}

/* DS matrices are premultiplied. An input translation changes only row 3.
 * A scale changes only rows 0..2. POSVEC applies translation to both
 * matrices but only the position matrix receives a scale. */
static inline fx32 *ctr_matrix(G3dMtxStack *st)
{
    if (st->mode == G3D_MTX_MODE_TEXTURE) return st->tex.m;
    st->clip_dirty = 1;
    return st->mode == G3D_MTX_MODE_PROJECTION ? st->proj.m : st->pos.m;
}

static inline void ctr_translate(fx32 *m, fx32 x, fx32 y, fx32 z)
{
    for (u32 i = 0; i < 4; ++i)
        m[12+i] += ctr_dot3(x, y, z, m[i], m[4+i], m[8+i]);
}

static inline void ctr_scale(fx32 *m, fx32 x, fx32 y, fx32 z)
{
    for (u32 i = 0; i < 4; ++i) {
        m[i] = (fx32)(((s64)x * m[i]) >> FX32_SHIFT);
        m[4+i] = (fx32)(((s64)y * m[4+i]) >> FX32_SHIFT);
    }
    if (z == FX32_ONE) return;
    for (u32 i = 0; i < 4; ++i)
        m[8+i] = (fx32)(((s64)z * m[8+i]) >> FX32_SHIFT);
}

/* The implicit fourth column of both input formats is [0,0,0,1].
 * Reading one old column before writing it makes in-place updates safe,
 * even for a destination with a perspective transform. */
static void ctr_rows(fx32 *restrict m, const fx32 *restrict p, int translate)
{
    /* Sprite rotations affect only the first two rows. */
    if (!translate && !(p[2] | p[5] | p[6] | p[7] | (p[8] ^ FX32_ONE))) {
        for (u32 i = 0; i < 4; ++i) {
            const fx32 x = m[i], y = m[4+i];
            m[i]   = ctr_dot3(x, y, 0, p[0], p[1], 0);
            m[4+i] = ctr_dot3(x, y, 0, p[3], p[4], 0);
        }
        return;
    }
    for (u32 i = 0; i < 4; ++i) {
        const fx32 x = m[i], y = m[4+i], z = m[8+i];
        m[i] = ctr_dot3(x, y, z, p[0], p[1], p[2]);
        m[4+i] = ctr_dot3(x, y, z, p[3], p[4], p[5]);
        m[8+i] = ctr_dot3(x, y, z, p[6], p[7], p[8]);
        if (translate) m[12+i] += ctr_dot3(x, y, z, p[9], p[10], p[11]);
    }
}

/* Geometry retains its capacity across swaps. Emit the whole primitive
 * batch with one capacity check. Leave growth and allocation failures to
 * the original add_poly path. */
static int ctr_emit_batch(const G3dGx *gx)
{
    G3dGeom *g = gx->out;
    const u32 n = gx->batch_count, mode = gx->begin_mode;
    const u32 stride = mode == G3D_PRIM_TRIANGLES ? 3 : mode == G3D_PRIM_QUADS ? 4 :
                       mode == G3D_PRIM_TRISTRIP ? 1 : 2;
    const u32 width = (mode & 1u) ? 4 : 3;
    if (!g || n < width) return 1;
    const u32 count = mode == G3D_PRIM_TRIANGLES ? n / 3 : mode == G3D_PRIM_QUADS ? n / 4 :
                      mode == G3D_PRIM_TRISTRIP ? n - 2 : (n - 2) / 2;
    if (count > g->cap_polys - g->n_polys || count > 0x3fffffffu ||
        count * width > g->cap_idx - g->n_idx)
        return 0;
    G3dPoly *p = g->polys + g->n_polys;
    u32 *idx = g->idx + g->n_idx;
    const u32 attr = gx->poly_attr, tex = gx->teximage, pal = gx->pltt_base;
    u32 vertex = gx->batch_first, first = g->n_idx;
    for (u32 j = 0; j < count; ++j) {
        *p++ = (G3dPoly){first, width, attr, tex, pal};
        idx[0] = vertex;
        if (width == 4) {
            const u32 swap = mode == G3D_PRIM_QUADSTRIP;
            idx[1] = vertex + 1;
            idx[2] = vertex + 2 + swap;
            idx[3] = vertex + 3 - swap;
        } else {
            const u32 swap = (mode == G3D_PRIM_TRISTRIP) & j;
            idx[1] = vertex + 1 + swap;
            idx[2] = vertex + 2 - swap;
        }
        vertex += stride;
        first += width;
        idx += width;
    }
    g->n_polys += count;
    g->n_idx = first;
    return 1;
}
