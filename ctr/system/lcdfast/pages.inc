/* Rebuild only the parts of a CPU compositor window that can be sampled
 * this frame. Use the live page mapping every time, including NULL pages
 * (gather zeroes those). No cache or dirty tracking across frames. */
static int ctr_text_pages(Engine *e, const u8 *const *pages, u32 enabled)
{
    /* 512 KiB main window plus the 64 KiB mirrored guard. A screen map
     * spans at most two pages. A 10-bit tile number can select 1024
     * tiles of 32 or 64 bytes starting on a page boundary. */
    u8 need[(0x80000u + BG_GUARD) / G2D_HW_PAGE_SIZE] = {0};
    const u32 count = e->bg_size / G2D_HW_PAGE_SIZE;
    for (u32 n = 0; n < 4; ++n) {
        if (!(enabled & (0x100u << n))) continue;
        const u16 cnt = reg16(e, REG_BG0CNT + 2*n);
        /* Raster caching compares the entire window, including regions
         * outside the visible tilemap. Keep that window fully populated. */
        if (k_bg_kind[e->dispcnt & 7][n] != KIND_TEXT ||
            ((cnt & 0x80u) && (e->dispcnt & 0x40000000u))) return 0;
        const u32 map = screen_base(e, cnt);
        const u32 map_bytes = 2048u << (((cnt >> 14) & 1u) + (cnt >> 15));
        need[map / G2D_HW_PAGE_SIZE] = 1;
        need[(map + map_bytes - 1) / G2D_HW_PAGE_SIZE] = 1;
        const u32 first = char_base(e, cnt) / G2D_HW_PAGE_SIZE;
        const u32 num = (cnt & 0x80u) ? 4 : 2;
        for (u32 i = 0; i < num; ++i) need[first + i] = 1;
    }
    /* A wrapped page goes in the guard at its actual read offset. */
    for (u32 i = 0; i < count + BG_GUARD / G2D_HW_PAGE_SIZE; ++i)
        if (need[i]) gather(e->bgv + i*G2D_HW_PAGE_SIZE, pages + (i & (count-1)), 1);
    return 1;
}

static void ctr_obj_pages(Engine *e, const u8 *const *pages)
{
    const u32 count = e->obj_size / G2D_HW_PAGE_SIZE;
    const u32 step = 32u << ((e->dispcnt >> 20) & 3u);
    const u8 *oam = e->hw->oam;
    if (!oam || e->exp_slot >= 0) {
        gather(e->objv, pages, count);
        return;
    }
    if (!e->main) oam += 0x400;
    u32 need = 0;
    for (u32 i = 0; i < 128; ++i) {
        const u8 *obj = oam + i*8;
        const u32 a0 = bw_rd16(obj), shape = a0 >> 14;
        if ((a0 & 0x300u) == 0x200u || shape == 3) continue;
        if ((a0 & 0xc00u) == 0xc00u) { /* bitmap OBJ */
            gather(e->objv, pages, count);
            return;
        }
        const u32 size = bw_rd16(obj+2) >> 14, tile = bw_rd16(obj+4) & 1023u;
        const u32 w = g2d_obj_width(shape, size), h = g2d_obj_height(shape, size);
        const u32 bytes = w * ((a0 & 0x2000u) ? 8 : 4);
        /* Match obj_texels and obj_player_colors. 1D tiles are contiguous,
         * 2D tile rows have a 1024-byte stride. Both spans are shorter
         * than one page, even for a 64x64 8bpp sprite. */
        const u32 start = tile * ((e->dispcnt & 16u) ? step : 32u);
        const u32 stride = (e->dispcnt & 16u) ? bytes : 1024u;
        const u32 end = start + (h/8 - 1)*stride + bytes - 1;
        need |= 1u << ((start / G2D_HW_PAGE_SIZE) & (count-1));
        need |= 1u << ((end / G2D_HW_PAGE_SIZE) & (count-1));
    }
    for (u32 i = 0; need; ++i, need >>= 1)
        if (need & 1) gather(e->objv + i*G2D_HW_PAGE_SIZE, pages+i, 1);
}
