/* Overlay 76 takes a 256x192 screen texture, then the field gives way
 * to the battle under a full-screen flash. Only modify the final LCD
 * image. The captured VRAM, scroll and original centre remain intact. */
extern int bw_overlay_is_loaded(u32 id);
extern u32 bw_io_read32(u32 addr);
extern u16 bw_io_read16(u32 addr);
extern void pica_previous_view(int views);

int ctr_encounter_view(const u8 *top, const u8 **left, const u8 **right)
{
    static int last_views, last_gpu;
    static unsigned gap;
    if (*left) {
        last_views = *right && *right!=*left ? 2 : 1;
        last_gpu = direct_image;
        direct_image = 0;
        gap = 0;
        return 0;
    }
    if (!last_views) return 0;
    if (!eidos3ds_wide || !top || ++gap>16 ||
        !(bw_io_read16(0x04000304u)&0x8000u)) goto stop;
    u32 dc = bw_io_read32(0x04000000u);
    u16 bright = bw_io_read16(0x0400006cu);
    if (dc!=0x00111718u && dc!=0x00111f18u && dc!=0x00111118u) goto stop;
    int encounter = bw_overlay_is_loaded(76);
    if (!encounter && !bw_overlay_is_loaded(93)) goto stop;
    if ((bright>>14)==1 && (bright&31)>=16) {
        /* Brightness 16 is flat white, including both margins. */
        for (int eye=0;eye<last_views;++eye)
            memset(display[eye],255,sizeof display[eye]);
        last_gpu = 0;
    } else if (encounter && !(bright&31) &&
               (bw_io_read32(0x04000064u)&0x7fffffffu)==0x00330010u) {
        if (last_gpu) {
            pica_previous_view(last_gpu);
            last_gpu=0;
        }
        for (int eye=0;eye<last_views;++eye)
            for (unsigned y=0;y<H;++y)
                memcpy(display[eye]+4*(y*CTR_WIDTH+B), top+4*y*W, 4*W);
    } else goto stop;
    *left=display[0];
    *right=last_views==2 && eidos3ds_depth ? display[1] : NULL;
    return 1;
stop:
    last_gpu=last_views=direct_image=0;
    return 0;
}
