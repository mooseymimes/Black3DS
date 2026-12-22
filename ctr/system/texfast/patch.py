"""Table-driven DS texture decoding. Same bytes as the original loops."""
from pathlib import Path
import sys


def patch(root):
    path = root / "engine/g3d/texture.c"
    s = path.read_text(encoding="utf-8")
    include = '#include "system/texfast/decode.inc"\n'
    if include not in s:
        def edit(old, new):
            nonlocal s
            if s.count(old) != 1:
                raise RuntimeError(f"Unexpected Eidos texture decoder near {old!r}")
            s = s.replace(old, new)

        edit("int g3d_texture_decode(G3dTexture *out,", include + "\nint g3d_texture_decode(G3dTexture *out,")
        # Compressed blocks can leave an edge unwritten. Everything else is
        # written in full, so clearing it first only costs time.
        edit("    rgba = (u8 *)calloc(n, 4);\n", "    rgba = (u8 *)(format == G3D_TEXFMT_COMP ? calloc(n, 4) : malloc((size_t)n * 4));\n")
        edit("    switch (format) {\n    case G3D_TEXFMT_DIRECT:\n        for", """    if (tf_decode((u32 *)rgba, format, n, texel, palette, pal_bytes, color0_transparent)) {
        if (format == G3D_TEXFMT_PAL16) {
            avatar_hook(rgba, width, height, texel, palette, pal_bytes, color0_transparent);
        }
    } else switch (format) {
    case G3D_TEXFMT_DIRECT:
        for""")
        # Few pictures show the player. Ask before unpacking every texel.
        edit("static void avatar_hook(", "extern int avatar_known(const u16 *pal) __attribute__((weak));\n\nstatic void avatar_hook(")
        edit("    if (w > 256 || h > 2048) {\n", """    if (avatar_known != NULL && !avatar_known(p16)) {
        return;
    }
    if (w > 256 || h > 2048) {
""")
        path.write_text(s, encoding="utf-8")

    path = root / "engine/avatar/avatar.c"
    s = path.read_text(encoding="utf-8")
    if "int avatar_known(" not in s:
        anchor = "void avatar_bump_version(void)\n"
        if s.count(anchor) != 1:
            raise RuntimeError("Unexpected Eidos player palettes")
        s = s.replace(anchor, """/* Whether avatar_recolor could change a picture in this palette at all. */
int avatar_known(const u16 *pal)
{
    return avatar_init() == 0 && set_of(pal) >= 0;
}

""" + anchor)
        path.write_text(s, encoding="utf-8")


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
