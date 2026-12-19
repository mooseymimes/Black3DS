"""Integrate the native 3DS backend into a build copy of Eidos."""
from pathlib import Path
import sys


def patch(source: str) -> str:
    def replace(old: str, new: str) -> None:
        nonlocal source
        if source.count(old) != 1:
            raise RuntimeError(f"Unexpected demo/eidos_boot.c around {old!r}")
        source = source.replace(old, new)

    # Upstream declares this in the SDL block, although the main game
    # loop uses it to read environment switches even without SDL.
    start = source.index("/* A test switch the frame loop checks")
    stop = source.index("static void boot_flash_watch(", start)
    switches = source[start:stop]
    replace(switches, "")
    replace('#include "input.h"', '''#include "input.h"
#if defined(__3DS__) && !EIDOS_BOOT_SDL
#include "present.h"
#include "wide.h"
/* The desktop UI script doesn't exist on this target. The SDK's timed
 * input scripts and --press remain active through bw_input_frame(). */
#define eidos_ui_script_quit() 0
#define eidos_ui_script_frozen() 0
#endif
''' + switches)
    replace("#if EIDOS_BOOT\ntypedef struct TestModCopy",
            "#if EIDOS_BOOT && EIDOS_BOOT_SDL\ntypedef struct TestModCopy")

    replace('''    if (window) {
        fprintf(stderr, "eidos_boot: built without SDL; running headless\\n");
    }''', '''#ifdef __3DS__
    (void)window;
    boot_ensure_screens(&g_run);
#else
    if (window) {
        fprintf(stderr, "eidos_boot: built without SDL; running headless\\n");
    }
#endif''')

    # Compose the two DS screens in the normal capture pass. Calling the
    # compositor again for an eye would advance DISPCAPCNT twice.
    replace('''    if (!(bw_io_read32(G2D_HW_DISPCAPCNT) & 0x80000000u)) {
        return;
    }
    boot_ensure_screens(run);''', '''#if defined(__3DS__) && !EIDOS_BOOT_SDL
    if (run->lag_skip && !(bw_io_read32(G2D_HW_DISPCAPCNT) & 0x80000000u))
        return;
#else
    if (!(bw_io_read32(G2D_HW_DISPCAPCNT) & 0x80000000u)) {
        return;
    }
#endif
    boot_ensure_screens(run);''')

    replace("    bw_input_frame();", '''#if defined(__3DS__) && !EIDOS_BOOT_SDL
    {
        CtrInput pad;
        BwInputState state;
        if (!ctr_present_poll(&pad)) {
            boot_finish(0, "closed");
            return;
        }
        state.buttons = pad.buttons;
        state.touch = pad.touch;
        state.touch_x = pad.touch_x;
        state.touch_y = pad.touch_y;
        state.lid_closed = 0;
        bw_input_set_host(&state);
        eidos3ds_depth = pad.depth;
        if (pad.toggle_wide) eidos3ds_wide = !eidos3ds_wide;
        run->lag_skip = pad.skip;
    }
#endif
    bw_input_frame();''')

    replace("    if (!audio_device) {", '''#if defined(__3DS__) && !EIDOS_BOOT_SDL
    audio_device = ctr_present_audio(bw_snd_render, BW_AUDIO_RATE);
    if (!run->lag_skip) {
        const u8 *left = eidos3ds_screen(0);
        const u8 *right = eidos3ds_depth && left ? eidos3ds_screen(1) : NULL;
        ctr_present_draw(run->top, run->bottom, left, right);
    }
#endif
    if (!audio_device) {''')
    return source


if __name__ == "__main__":
    boot = Path(sys.argv[1]) / "demo" / "eidos_boot.c"
    boot.write_text(patch(boot.read_text(encoding="utf-8")), encoding="utf-8")
