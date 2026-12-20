/* aptMainLoop calls APTHOOK_ONSUSPEND before libctru queries the live
 * LCD formats for its screen capture. Present an ordinary mono BGR8 pair
 * just for that handoff. The last RGBA8 game frame stays in the other
 * buffers so restoring it takes no allocation or second conversion. */
static struct {
    u32 *top, *bottom;
    bool stereo, preview;
} home_frame;

static void home_note(u32 *top, u32 *bottom, bool stereo)
{
    home_frame.top = top;
    home_frame.bottom = bottom;
    home_frame.stereo = stereo;
}

static bool home_wait(void)
{
    /* The LCDs latch independently. Don't block APT indefinitely on
     * VBlank if the system has already taken display ownership. */
    for (unsigned i=0; i<50; ++i) {
        if (!gspHasGpuRight()) return false;
        if (!gspIsPresentPending(GSP_SCREEN_TOP) &&
            !gspIsPresentPending(GSP_SCREEN_BOTTOM)) return true;
        svcSleepThread(1000000);
    }
    return false;
}

static bool home_copy(u8 *dst, const u32 *src, unsigned pixels)
{
    /* Both layouts are rotated identically. PDC reads 0xRRGGBBAA in
     * little-endian order. Drop alpha without moving the source. */
    for (unsigned i=0; i<pixels; ++i) {
        u32 color = src[i];
        *dst++ = color >> 8;
        *dst++ = color >> 16;
        *dst++ = color >> 24;
    }
    return !R_FAILED(GSPGPU_FlushDataCache(dst - pixels*3, pixels*3));
}

static void home_hook(APT_HookType type, void *arg)
{
    (void)arg;
    if (type == APTHOOK_ONRESTORE && home_frame.preview) {
        bool ready = home_wait();
        gfxSetScreenFormat(GFX_TOP, GSP_RGBA8_OES);
        gfxSetScreenFormat(GFX_BOTTOM, GSP_RGBA8_OES);
        gfxSet3D(home_frame.stereo);
        if (ready) {
            gfxScreenSwapBuffers(GFX_TOP, home_frame.stereo);
            gfxScreenSwapBuffers(GFX_BOTTOM, false);
        } else {
            /* The next game draw will take over both displays. */
            home_note(NULL, NULL, false);
        }
        home_frame.preview = false;
        fprintf(stderr, "CTR HOME restored, frame %d\n", ready);
        return;
    }
    if (type != APTHOOK_ONSUSPEND || home_frame.preview ||
        !home_frame.top || !home_frame.bottom ||
        gfxGetScreenFormat(GFX_TOP) != GSP_RGBA8_OES ||
        gfxGetScreenFormat(GFX_BOTTOM) != GSP_RGBA8_OES || !home_wait()) return;

    u8 *top = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    u8 *bottom = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (!top || !bottom || top == (u8 *)home_frame.top ||
        bottom == (u8 *)home_frame.bottom) return;
    /* Both displays can now come from GX. CPU writes are flushed at
     * submission. Invalidate before reading either completed image. */
    if (R_FAILED(GSPGPU_InvalidateDataCache(home_frame.top, 400*240*4))) return;
    if (R_FAILED(GSPGPU_InvalidateDataCache(home_frame.bottom, 320*240*4))) return;
    if (!home_copy(top, home_frame.top, 400*240)) return;
    /* A packed preview replaces one cached touch image. Discard both
     * kinds of dirty tracking even if the final cache flush fails. */
    lower_valid[0] = lower_valid[1] = NULL;
    ctr_band_buffers[0].address = ctr_band_buffers[1].address = NULL;
    if (!home_copy(bottom, home_frame.bottom, 320*240)) return;

    gfxSet3D(false);
    gfxSetScreenFormat(GFX_TOP, GSP_BGR8_OES);
    gfxSetScreenFormat(GFX_BOTTOM, GSP_BGR8_OES);
    gfxScreenSwapBuffers(GFX_TOP, false);
    gfxScreenSwapBuffers(GFX_BOTTOM, false);
    home_frame.preview = true;
    bool ready = home_wait();
    fprintf(stderr, "CTR HOME mono preview, latched %d, game 3D %d\n",
            ready, home_frame.stereo);
}
