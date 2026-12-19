"""Apply after system/geometry.py and system/fifo/patch.py."""
from pathlib import Path
import sys


def patch(root):
    path = root / "engine/g3d/hw3d.c"
    old = s = path.read_text()
    if "static u32 ctr_texture_revision(" not in s:
        s = validation(s)
    if "unsigned ctr_release_decoded_textures(void)" not in s:
        s = budget(s)
    if old != s:
        path.write_text(s)


def validation(s):
    def edit(old, new):
        nonlocal s
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected Eidos or geometry patch near {old!r}")
        s = s.replace(old, new)

    declaration = "typedef struct TexStore {\n    u32 ctr_next;"
    edit(declaration, declaration + "\n    u32 ctr_revision, ctr_avatar;")
    anchor = "static void store_clear(void)"
    edit(anchor, Path(__file__).with_name("validate.inc").read_text() + "\n" + anchor)
    edit("    g_hw.n_cache = 0;", "    ctr_tex_advance();\n    g_hw.n_cache = 0;")

    # Compare the original key and avatar generation before returning the
    # same 64-bit content hash PICA received when the texture was decoded.
    palette = """        u32 poff = ((pltt & 0x1FFFu) << (fmt == G3D_TEXFMT_PAL4 ? 3 : 4)) % PAL_SPACE;
        if (pbytes > PAL_SPACE - poff)
            pbytes = PAL_SPACE - poff;"""
    edit(palette, "")
    edit("    const unsigned bucket = ctr_bucket(key_tex, key_pal);\n    for (i = ctr_store_head",
         "    for (i = ctr_store_head")
    edit("    texel = NULL;\n    if (fmt != G3D_TEXFMT_COMP)", """    u32 poff = ((pltt & 0x1FFFu) << (fmt == G3D_TEXFMT_PAL4 ? 3 : 4)) % PAL_SPACE;
    if (pbytes > PAL_SPACE - poff) pbytes = PAL_SPACE - poff;
    const u32 avatar = avatar_version ? avatar_version() : 0;
    const unsigned bucket = ctr_bucket(key_tex, key_pal);
    const u32 revision = ctr_texture_revision(fmt, addr, bytes, poff, pbytes);
#ifdef __3DS__
    if (CTR_SUMMIT_ACTIVE && ctr_collect) ++ctr_tex_checks;
#endif
    if (revision) {
        for (i = ctr_store_head[bucket]; i; i = g_store[i-1].ctr_next) {
            const TexStore *s = &g_store[i-1];
            if (s->key_tex == key_tex && s->key_pal == key_pal &&
                s->ctr_revision == revision && s->ctr_avatar == avatar) {
#ifdef __3DS__
                if (CTR_SUMMIT_ACTIVE && ctr_collect) ++ctr_tex_current;
#endif
                *hash_out = s->hash;
                *out = s->tex;
                return s->ok ? 0 : -1;
            }
        }
    }
    texel = NULL;
    if (fmt != G3D_TEXFMT_COMP)""")
    edit("(u64)avatar_version() * 0x9E3779B97F4A7C15ull", "(u64)avatar * 0x9E3779B97F4A7C15ull")
    edit("            if (s->hash == hash) {", """            s->ctr_revision = revision;
            s->ctr_avatar = avatar;
            if (s->hash == hash) {""")
    edit("        s->key_tex = key_tex;", """        s->ctr_revision = revision;
        s->ctr_avatar = avatar;
        s->key_tex = key_tex;""")
    return s


def budget(s):
    # Support incrementally restaging a build with validation already installed.
    def edit(old, new, count=1):
        nonlocal s
        if s.count(old) != count:
            raise RuntimeError(f"Unexpected Eidos texture cache near {old!r}")
        s = s.replace(old, new)

    edit("    u32 ctr_revision, ctr_avatar;", "    u32 ctr_revision, ctr_avatar, ctr_touched;")
    edit("static int g_snap_on;\n", "")
    edit("static void store_clear(void)", """static int g_snap_on;
static unsigned ctr_tex_bytes;

static void store_clear(void)""")
    edit("    g_n_store = 0;", "    ctr_tex_bytes = 0;\n    g_n_store = 0;")
    anchor = "/* engine/avatar/avatar.h:"
    edit(anchor, Path(__file__).with_name("budget.inc").read_text() + "\n" + anchor)
    edit("            const TexStore *s = &g_store[i-1];",
         "            TexStore *s = &g_store[i-1];")
    edit("                *hash_out = s->hash;",
         "                s->ctr_touched = ctr_tex_swap;\n                *hash_out = s->hash;")
    # Both the content-hash fallback and a new key become live this swap.
    edit("s->ctr_revision = revision;", "s->ctr_touched = ctr_tex_swap; s->ctr_revision = revision;", 2)
    edit("            g3d_texture_free(&s->tex);   /* changed: decode again */",
         """            ctr_tex_bytes -= ctr_tex_payload(s);
            g3d_texture_free(&s->tex);   /* changed: decode again */""")
    edit("s->ok = rc == 0;", "s->ok = rc == 0; ctr_tex_bytes += ctr_tex_payload(s);", 2)
    edit("""    if (g_n_store > TEX_STORE_MAX) {
        store_clear();     /* between frames: nothing borrows from it now */
    }""", "    ctr_tex_trim();")
    return s


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
