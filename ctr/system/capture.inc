/* A dropped LCD update still needs to write the capture bank, including
 * blends that read back the previous frame. Reuse the two unpresented
 * output buffers for RGBA and 6-bit RGB scratch space. */
int ctr_capture_only(const G2dHwState *hw, const u8 *rgba3d, u8 *work, u8 *rgb)
{
    if (!hw->io || !hw->pal || !hw->oam || !work || !rgb) return -1;
    u32 cap = bw_rd32(hw->io + (G2D_HW_DISPCAPCNT - BW_DS_IO_BASE));
    if (!(cap & 0x80000000u)) return -1;
    const int graphics = ((cap >> 29) & 3u) != 1u && !(cap & 0x01000000u);
    u32 flags = 0;
    if (graphics) {
        g2d_tables_init();
        int hold = g_gpu_hold;
        g_gpu_hold = 1;
        int rc = render_engine(hw, G2D_HW_MAIN, 1u, rgba3d, work, &flags, rgb, -2);
        g_gpu_hold = hold;
        if (rc) return -1;
    }
    capture(hw, cap, rgba3d, graphics ? rgb : NULL, &flags);
    return 0;
}

#ifdef __3DS__
int ctr_capture_skipped_ds(const u8 *rgba3d, u8 *work, u8 *rgb)
{
    G2dHwState hw;
    g2d_hw_state_from_dsmem(&hw);
    if (ctr_capture_only(&hw, rgba3d, work, rgb)) return -1;
    u32 cap = bw_io_read32(G2D_HW_DISPCAPCNT);
    bw_io_write32(G2D_HW_DISPCAPCNT, cap & 0x7FFFFFFFu);
    return 0;
}
#endif
