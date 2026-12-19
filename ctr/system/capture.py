"""Retain the DS capture side effect without rendering both LCDs on a skipped tick."""
from pathlib import Path
import sys

def patch(root):
    path = root / "engine/g2d/hwcompose.c"
    text = path.read_text()
    if "int ctr_capture_only(" not in text:
        old = "    out6 = (u8 *)malloc((size_t)SCREEN_PX * scale * scale * 3u);"
        assert text.count(old) == 1
        text = text.replace(old, """    /* Only the pre-brightness composition feeds the capture circuit.
     * In this mode the LCD image is discarded, even for bank display. */
    if (exp_slot == -2) {
        rc = compose_graphics(e, rgba3d, rgba, graphics6);
        goto done;
    }
""" + old)
        text += "\n" + Path(__file__).with_suffix(".inc").read_text()
        path.write_text(text)
    if '#include "pica/capture.inc"' not in text:
        path.write_text(text + '\n#ifdef __3DS__\n#include "pica/capture.inc"\n#endif\n')

    path = root / "demo/eidos_boot.c"
    if not path.exists():
        return
    text = path.read_text()
    if "ctr_capture_skipped_ds(" not in text:
        old = "    (void)g2d_hw_render_dsmem(g3d_hw_frame(), run->top, run->bottom, unsupported);"
        assert text.count(old) == 1
        path.write_text(text.replace(old, """#if defined(__3DS__) && !EIDOS_BOOT_SDL
    if (run->lag_skip) {
        extern int ctr_capture_skipped_ds(const u8 *, u8 *, u8 *);
        const u32 cap = bw_io_read32(G2D_HW_DISPCAPCNT);
        /* Source B alone reads a VRAM bank, never the pending 3D image. */
        const u8 *src = ((cap >> 29) & 3u) == 1u ? NULL : g3d_hw_frame();
        if (!ctr_capture_skipped_ds(src, run->top, run->bottom)) return;
    }
#endif
""" + old))
    text = path.read_text()
    if "extern void ctr_pica_commit(void);" not in text:
        anchor = "static void boot_screenshot(BootRun *run, u64 n)\n{"
        assert text.count(anchor) == 1
        text = text.replace(anchor, anchor + """
#if defined(__3DS__) && !EIDOS_BOOT_SDL
    extern void ctr_pica_commit(void);
    ctr_pica_commit();
#endif""")
        anchor = "    CTR_END(METRIC_AUDIO, sound_begin);"
        assert text.count(anchor) == 1
        text = text.replace(anchor, anchor + """
    extern void ctr_pica_commit(void);
    ctr_pica_commit();""")
        path.write_text(text)
    if "ctr_pica_capture(" not in text:
        old = '    if (run->lag_skip) {\n        extern int ctr_capture_skipped_ds'
        assert text.count(old) == 1
        path.write_text(text.replace(old, '''    extern int ctr_pica_capture(u8 *, u8 *, int);
    if (ctr_pica_capture(run->top, run->bottom, run->lag_skip)) return;
''' + old))

if __name__ == "__main__":
    patch(Path(sys.argv[1]))
