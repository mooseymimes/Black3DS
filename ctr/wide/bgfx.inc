/* Battle BG3 normally holds message panels. Only the effect VM's
 * archive 0x5f upload takes temporary ownership of this plane. */
static unsigned bgfx_height;

void ctr_bgfx_clear(void)
{
    bgfx_height = 0;
}

void ctr_bgfx_load(unsigned file)
{
    /* The original effect archive has 43 map/tiles/palette triples.
     * Only the final map overwrites just the upper half of BG3. */
    bgfx_height = file > 126 || file % 3 ? 0 : file == 126 ? 256 : 512;
}

int ctr_bgfx_active(void)
{
    return bgfx_height && eidos3ds_wide &&
           bw_overlay_is_loaded(93) && bw_overlay_is_loaded(94);
}

/* Each eye's two strips share a 64-pixel stride. Select the corresponding
 * 32-pixel window in the 3D source, while BG3 samples the actual adjacent
 * map columns. Retain its layer index for priority and BLDCNT. */
int ctr_bgfx_sides(const G2dFrameDesc *desc, const u8 *margins, u8 *out, u32 brightness)
{
    if (!ctr_bgfx_active() || !desc->g3d || !desc->bgs || desc->n_bgs < 4 ||
        !desc->bgs[3].enabled || desc->n_rasters || desc->n_abgs) return 0;
    const G2dWindows *win = desc->windows;
    if (win && (win->win0.enabled || win->win1.enabled || win->obj_enabled)) return 0;
    const G2dBgLayer *bg = &desc->bgs[3];
    if (!bg->wrap || bg->screen_size != G2D_BG_SIZE_512x512 ||
        (bgfx_height == 256 && (unsigned)bg->vofs > 256 - H)) return 0;
    G2dLayer3d layer = *desc->g3d;
    if (!layer.enabled || layer.width != W || layer.height != H ||
        layer.hofs || layer.scale > 1 || layer.bg_index) return 0;

    static u8 half[H * B * 4];
    G2dBgLayer planes[4] = {0};
    planes[3] = *bg;
    layer.rgba = margins;
    layer.width = SIDES;
    G2dFrameDesc side = {0};
    side.g3d = &layer;
    side.bgs = planes;
    side.n_bgs = 4;
    side.backdrop_pal = desc->backdrop_pal;
    side.blend = desc->blend;
    for (unsigned x = 0; x < SIDES; x += B) {
        layer.hofs = x;
        planes[3].hofs = (bg->hofs + (x ? W : -B)) & 511;
        side.out6 = desc->out6;
        compose(&side, half, B, brightness);
        for (unsigned y = 0; y < H; ++y)
            memcpy(out + (y * SIDES + x) * 4, half + y * B * 4, B * 4);
    }
    return 1;
}
