/* The sub engine has no 3D plane and never feeds the DS display capture.
 * Keep the last successful 1x sub image. Compare the actual mapped input
 * bytes, since game code also writes VRAM via ordinary pointers. */
extern u32 avatar_version(void) __attribute__((weak));
extern u32 avatar_card_generation(void) __attribute__((weak));

typedef struct CtrSubImage {
    u8 regs[0x70], pal[1024], oam[1024];
    u8 pages[16][G2D_HW_PAGE_SIZE];
    u8 ext[5][G2D_HW_EXTPAL_SLOT_SIZE];
    u8 rgba[SCREEN_PX * 4];
    u32 mapped, flags, avatar, card;
    int valid;
} CtrSubImage;

static int ctr_changes(u8 *prev, const u8 *src, size_t n)
{
    if (!memcmp(prev, src, n)) return 0;
    memcpy(prev, src, n);
    return 1;
}

static int ctr_sub_same(CtrSubImage *s, const G2dHwState *hw)
{
    const u8 *regs = hw->io + REG_SUB_BASE;
    const u32 dc = bw_rd32(regs);
    u32 mapped = 0;
    int dirty = ctr_changes(s->regs, regs, sizeof(s->regs));
    dirty |= ctr_changes(s->pal, hw->pal + 1024, sizeof(s->pal));
    if (dc & 0x1000)
        dirty |= ctr_changes(s->oam, hw->oam + 1024, sizeof(s->oam));
    for (u32 i = 0; i < 16; ++i) {
        const u8 *p = i < 8 ? hw->bg_page[1][i] : hw->obj_page[1][i-8];
        if (!p || !(dc & (i < 8 ? 0xf00 : 0x1000))) continue;
        mapped |= 1u << i;
        dirty |= ctr_changes(s->pages[i], p, sizeof(s->pages[i]));
    }
    for (u32 i = 0; i < 5; ++i) {
        const u8 *p = i < 4 ? hw->bg_extpal[1][i] : hw->obj_extpal[1];
        if (!p || !(dc & (i < 4 ? 0x40000000u : 0x80000000u))) continue;
        mapped |= 1u << (16+i);
        dirty |= ctr_changes(s->ext[i], p, sizeof(s->ext[i]));
    }
    const u32 avatar = avatar_version ? avatar_version() : 0;
    const u32 card = avatar_card_generation ? avatar_card_generation() : 0;
    dirty |= s->avatar != avatar || s->card != card || s->mapped != mapped;
    s->avatar = avatar;
    s->card = card;
    s->mapped = mapped;
    return s->valid && !dirty;
}

static void ctr_sub_frame(EngineJobs *j)
{
    static CtrSubImage s;
    const u32 dc = bw_rd32(j->hw->io + REG_SUB_BASE);
    const int use = !g_gpu_export && j->sub_scale == 1 && !g_bg_only &&
        !g_shift_x && !g_shift_y && !g_obj_dx && !g_obj_dy &&
        (dc & 0x30080u) == 0x10000u && j->hw->pal && j->hw->oam;
    if (use && ctr_sub_same(&s, j->hw)) {
        memcpy(j->sub_out, s.rgba, sizeof(s.rgba));
        j->sub_flags = s.flags;
        j->sub_rc = 0;
        g_gpu_skipped[1] = 0;
        return;
    }
    j->sub_rc = render_engine(j->hw, G2D_HW_SUB, j->sub_scale, NULL,
                              j->sub_out, &j->sub_flags, NULL, 1);
    s.valid = use && j->sub_rc == 0;
    if (s.valid) {
        memcpy(s.rgba, j->sub_out, sizeof(s.rgba));
        s.flags = j->sub_flags;
    }
}
