#pragma once

/* A visible OBJ needs the compositor's priority and blend logic. Determine
 * occupancy without gathering 256 KiB of OBJ VRAM for an empty plane. */
static int ctr_empty_obj_decode(const G2dHwState *hw, u32 dc)
{
    Engine *e = calloc(1, sizeof(*e));
    if (!e) return 0;
    e->main = 1;
    e->scale = 1;
    e->hw = hw;
    e->io = hw->io;
    e->exp_slot = -1;
    e->dispcnt = dc & ~0xf00u;
    int empty = alloc_engine(e) == 0 && build_objs(e) == 0;
    for (u32 i = 0; empty && i < SCREEN_PX; i += 8)
        empty = objs_none8(e, i);
    engine_free(e);
    free(e);
    return empty;
}

/* For 1D tiled sprites the entire image is consecutive, including the
 * rows used for affine and mosaic. An absent page reads as index zero.
 * Like obj_texels(), wrap at the end of the main OBJ address space. */
static int ctr_obj_nonzero(const G2dHwState *hw, u32 off, u32 size)
{
    static const u8 zero[64*64];
    while (size) {
        u32 in = off % G2D_HW_PAGE_SIZE, n = G2D_HW_PAGE_SIZE - in;
        const u8 *p = hw->obj_page[0][off / G2D_HW_PAGE_SIZE % G2D_HW_OBJ_PAGES];
        if (n > size) n = size;
        if (p && memcmp(p + in, zero, n)) return 1;
        off += n;
        size -= n;
    }
    return 0;
}

static int ctr_empty_obj(const G2dHwState *hw, u32 dc)
{
    if (!(dc & 0x1000u)) return 1;
    if (g_shared_main) return ctr_empty_obj_decode(hw, dc);
    for (u32 i = 0; i < 128; ++i) {
        const u8 *entry = hw->oam + 8*i;
        u32 a = bw_rd16(entry), mode = (a >> 10) & 3u, shape = a >> 14;
        /* Disabled, prohibited shape or OBJ-window-only (no OBJ index). */
        if ((a & 0x300u) == 0x200u || shape == 3 || mode == 2) continue;
        u32 b = bw_rd16(entry+2), c = bw_rd16(entry+4);
        u32 w = g2d_obj_width(shape, b >> 14), h = g2d_obj_height(shape, b >> 14);
        u32 dbl = (a & 0x300u) == 0x300u;
        u32 x = (b + (u32)g_obj_dx) & 511u, y = (a + (u32)g_obj_dy) & 255u;
        /* A rectangle that wraps around either DS coordinate limit
         * may still cover the left or top edge. */
        if ((x >= SCREEN_W && x + (w << dbl) <= 512u) ||
            (y >= SCREEN_H && y + (h << dbl) <= 256u)) continue;
        if (mode == 3 || !(dc & 0x10u)) return ctr_empty_obj_decode(hw, dc);
        u32 addr = (c & 0x3ffu) << (5 + ((dc >> 20) & 3u));
        u32 size = (w * h) >> !(a & 0x2000u);
        if (!ctr_obj_nonzero(hw, addr, size)) continue;
        /* With no clipping, transform or mosaic every texel is drawn.
         * Overlap can only replace a visible index with another one. */
        if (!(a & 0x1100u) && x + w <= SCREEN_W && y + h <= SCREEN_H) return 0;
        return ctr_empty_obj_decode(hw, dc);
    }
    return 1;
}
