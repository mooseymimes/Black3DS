/* Sub has no 3D input. Its normal six_of() fold rounds each eight-bit
 * channel to five bits, then widens to six. Keep the neutral composition
 * across master fades and derive the displayed copy from that same fold.
 * A repeated fade setting needs only a copy to the caller's current LCD. */
static void ctr_sub_fade(u8 *dst, const u8 *src, unsigned mb)
{
    if ((mb & 31) == 16) {
        ctr_lcd_fill(dst, ctr_lcd_channel(0, mb));
        return;
    }
    u8 colors[32], lut[256];
    for (unsigned i = 0; i < 32; ++i)
        colors[i] = ctr_lcd_channel(i, mb);
    for (unsigned i = 0; i < 256; ++i)
        lut[i] = colors[(i * 31 + 127) / 255];
    for (unsigned i = 0; i < SCREEN_PX; ++i) {
        u32 px = lut[src[4*i]] | ((u32)lut[src[4*i+1]] << 8) |
                 ((u32)lut[src[4*i+2]] << 16) | 0xff000000u;
        memcpy(dst + 4*i, &px, 4);
    }
}

#include "system/lcdfast/menu.inc"
#include "system/crest.h"

/* The sub engine runs even for some captures which never reach the
 * lower LCD. Keep a revision for each group of eight source rows, so a
 * backbuffer can catch up across any number of intermediate images. */
static unsigned ctr_sub_bands[24];

static CtrSubImage ctr_sub;
static u32 ctr_logo_rows;

/* One writer at a time, including calls on the compositor worker. Only
 * direct LCD submissions may borrow the cache until the end of this frame. */
static const u8 *ctr_sub_render(EngineJobs *j, unsigned *version)
{
    static u8 faded[SCREEN_PX * 4];
    static unsigned faded_mb, displayed_mb, revision;
    static int previous_panel;
    const u8 *regs = j->hw->io + REG_SUB_BASE;
    const u32 dc = bw_rd32(regs);
    const int use = !g_gpu_export && j->sub_scale == 1 && !g_bg_only &&
        !g_shift_x && !g_shift_y && !g_obj_dx && !g_obj_dy &&
        (dc & 0x30080u) == 0x10000u && j->hw->pal && j->hw->oam;
    if (!use) {
        previous_panel=0;
        ctr_sub.valid = 0;
        j->sub_rc = render_engine(j->hw, G2D_HW_SUB, j->sub_scale, NULL,
                                  j->sub_out, &j->sub_flags, NULL, 1);
        return NULL;
    }
    j->sub_rc = 0;
    g_gpu_skipped[1] = 0;
    ctr_logo_rows = 0;
    const unsigned menu=ctr_menu_layout(regs);
    /* Check the old layout before updating the snapshot. Its page
     * comparison also invalidates the menu background on tile edits. */
    int reuse=menu && ctr_sub.valid && ctr_menu_layout(ctr_sub.regs)==menu &&
        (menu!=CTR_FIELD_MENU || bw_rd16(ctr_sub.regs+REG_BLDCNT)==bw_rd16(regs+REG_BLDCNT)) &&
        (ctr_sub.mapped&menu)==menu && !memcmp(ctr_sub.regs+0x10,regs+0x10,16) &&
        (menu!=CTR_BATTLE_AFFINE || !memcmp(ctr_sub.regs+0x30,regs+0x30,16));
    int reuse_pixels=CTR_PANEL_ACTIVE && reuse && previous_panel;
    unsigned bands=reuse_pixels ? ctr_panel_changes(ctr_sub.oam,j->hw->oam+1024) : ~0u;
    unsigned bg_edits=0;
    const int same = ctr_sub_same(&ctr_sub, j->hw, menu, &reuse, &reuse_pixels, &bands, &bg_edits);
    if (!same) {
        previous_panel=0;
        if ((ctr_sub.mapped&menu)!=menu ||
            !ctr_menu_render(&ctr_sub,j->hw,menu,reuse,reuse && reuse_pixels ? bands : ~0u,
                             bg_edits,&previous_panel))
            j->sub_rc = render_engine(j->hw, G2D_HW_SUB, 1, NULL,
                                      ctr_sub.rgba, &ctr_sub.flags, NULL, -3);
        ctr_sub.valid = j->sub_rc == 0;
        faded_mb = 0;
    }
    j->sub_flags = ctr_sub.flags;
    if (!ctr_sub.valid) return NULL;
    unsigned mb = ctr_lcd_brightness(bw_rd16(regs + REG_MASTER_BRIGHT));
    if (mb && faded_mb != mb) {
        ctr_sub_fade(faded, ctr_sub.rgba, mb);
        faded_mb = mb;
    }
    if (!same || mb != displayed_mb) {
        if (!++revision) ++revision;
        if (CTR_CREST_ACTIVE) {
            unsigned mask=(!mb && !displayed_mb && previous_panel && reuse && reuse_pixels)
                           ? bands : ~0u;
            if (revision==1) mask=~0u;
            for (unsigned i=0;i<24;++i)
                if (mask&(1u<<i)) ctr_sub_bands[i]=revision;
        }
        displayed_mb = mb;
    }
    if (version) *version = revision;
    return mb ? faded : ctr_sub.rgba;
}

static void ctr_sub_frame(EngineJobs *j)
{
    const u8 *pixels = ctr_sub_render(j, NULL);
    if (pixels) memcpy(j->sub_out, pixels, SCREEN_PX * 4);
}

static void ctr_sub_lcd(EngineJobs *j)
{
#ifdef __3DS__
    extern void ctr_present_lower(const unsigned char *, unsigned, const unsigned *);
    unsigned version = 0;
    const u8 *pixels = ctr_sub_render(j, &version);
    if (pixels) ctr_present_lower(pixels, version, CTR_CREST_ACTIVE ? ctr_sub_bands : NULL);
#else
    ctr_sub_frame(j);
#endif
}
