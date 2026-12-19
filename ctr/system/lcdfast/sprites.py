"""Skip invisible tiled OBJs and decode unflipped sprites into their final canvas."""
from pathlib import Path
import sys
from textwrap import indent


def patch(root):
    path = root / "engine/g2d/hwcompose.c"
    src = path.read_text()
    if "/* Black3DS tiled OBJ bounds" in src:
        return
    builder = "static int build_objs(Engine *e)\n{"
    decode = "        obj_texels(e, tile, w, h, bpp8, src);"
    flip = "            for (ty = 0; ty < h; ty++) {\n                const u8 *from = src +"
    colors = "            if (!bpp8 && mode != 2u && obj_player_colors("
    if any(src.count(key) != 1 for key in (builder, decode, flip, colors)):
        raise RuntimeError("Unexpected Eidos tiled sprite path")
    src = src.replace(builder, builder + """
    static const u8 blank[64 * 64] = {0};
    u32 blank_start = 0, blank_end = 0;""")
    start, end = src.index(flip), src.index(colors)
    src = (src[:start] + "            if (!direct) {\n" +
           indent(src[start:end], "    ") + "            }\n" + src[end:])
    path.write_text(src.replace(decode, """        /* Black3DS tiled OBJ bounds. Wrapped tails can still hit the
         * left or top edge. Bitmap mode above must set unsupported flags
         * even if no pixel will be visible. */
        const u32 x = (a1 + (u32)g_obj_dx) & 511u;
        const u32 y = (a0 + (u32)g_obj_dy) & 255u;
        const u32 twice = (a0 & 0x300u) == 0x300u;
        if ((x >= SCREEN_W && x + (w << twice) <= 512u) ||
            (y >= SCREEN_H && y + (h << twice) <= 256u)) {
            continue;
        }
        /* In 1D mode the whole image is contiguous unless it wraps.
         * Index zero never paints, even for affine, recoloured and window
         * OBJs. Reuse one proven blank span only for this OAM pass. */
        if (e->dispcnt & 0x10u) {
            const u32 start = tile * (32u << ((e->dispcnt >> 20) & 3u));
            const u32 bytes = (w * h) >> !bpp8;
            const u32 end = start + bytes;
            if (start >= blank_start && end <= blank_end) continue;
            if (end <= e->obj_size && !memcmp(e->objv + start, blank, bytes)) {
                blank_start = start;
                blank_end = end;
                continue;
            }
        }
        const int direct = !affine && !(a1 & 0x3000u);
        obj_texels(e, tile, w, h, bpp8, direct ? canvas : src);"""))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
