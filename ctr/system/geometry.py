"""ARM11 fast paths for Eidos' single-threaded GX command stream."""
from pathlib import Path
import sys


def patch(root):
    folder = root / "engine/g3d"

    def edit(file, *pairs):
        path = folder / file
        text = path.read_text(encoding="utf-8")
        for before, after in pairs:
            if text.count(before) != 1:
                raise RuntimeError(f"Unexpected {file} near {before!r}")
            text = text.replace(before, after)
        path.write_text(text, encoding="utf-8")

    # Manual mode partitions in submission order. Its keys don't need the
    # eight 64-bit software divisions per translucent quad. Reuse the sort
    # workspace across swaps. No other thread sorts on the 3DS.
    edit("raster.c",
         ("""    k = (SortKey *)malloc((size_t)g->n_polys * 3u * sizeof(*k));
    copy = (G3dPoly *)malloc((size_t)g->n_polys * sizeof(*copy));
    if (k == NULL || copy == NULL) {
        free(k);
        free(copy);
        return;
    }""",
          """    static SortKey *work;
    static u32 capacity;
    if (g->n_polys > capacity) {
        const size_t stride = 3u * sizeof(*k) + sizeof(*copy);
        if (g->n_polys > ((size_t)-1) / stride - 63u)
            return;
        u32 cap = (g->n_polys + 63u) & ~63u;
        SortKey *tmp = realloc(work, cap * stride);
        if (!tmp)
            return;
        work = tmp;
        capacity = cap;
    }
    k = work;
    copy = (G3dPoly *)(work + (size_t)capacity * 3u);"""),
         ("j = 0; k[i].translucent && j < p->count",
          "j = 0; !manual && k[i].translucent && j < p->count"),
         ("    free(k);\n    free(copy);\n}", "}"))

    # Both packed formats have a power-of-two pixel count per source byte.
    edit("texture.c",
         ("u32 per_byte = 8u / bits;", "u32 shift = bits == 2u ? 2u : 1u;"),
         ("texel[i / per_byte]", "texel[i >> shift]"),
         ("(i % per_byte)", "(i & ((1u << shift) - 1u))"))

    file = "hw3d.c"
    source = (folder / file).read_text(encoding="utf-8")
    alloc = source[source.index("    texel = (u8 *)malloc(bytes"):
                   source.index("    /* what the decode depends on:")]
    # Normal texels and palettes can be hashed and decoded straight from
    # the bank. Wrapped, discontiguous or compressed data needs staging.
    # Neither the decoder nor the cache retains the source pointers.
    fetch = """    texel = NULL;
    if (fmt != G3D_TEXFMT_COMP)
        texel = ctr_tex_span(BW_VSLOT_TEX, TEX_SPACE, addr, bytes);
    if (!texel) {
        texel = ctr_tex_workspace(0, bytes ? bytes : 1u);
        if (!texel)
            return -1;
        if (fmt == G3D_TEXFMT_COMP) {
            u32 blocks = (w / 4u) * (h / 4u);
            u32 iaddr = 0x20000u + ((addr & 0x1FFFFu) >> 1) +
                        (addr >= 0x40000u ? 0x10000u : 0u);
            copy_slot(BW_VSLOT_TEX, TEX_SPACE, addr, texel, blocks * 4u);
            copy_slot(BW_VSLOT_TEX, TEX_SPACE, iaddr, texel + blocks * 4u, blocks * 2u);
        } else {
            copy_slot(BW_VSLOT_TEX, TEX_SPACE, addr, texel, bytes);
        }
    }
    if (pbytes) {
        u32 poff = ((pltt & 0x1FFFu) << (fmt == G3D_TEXFMT_PAL4 ? 3 : 4)) % PAL_SPACE;
        if (pbytes > PAL_SPACE - poff)
            pbytes = PAL_SPACE - poff;
        pal = ctr_tex_span(BW_VSLOT_TEXPAL, PAL_SPACE, poff, pbytes);
        if (!pal) {
            pal = ctr_tex_workspace(1, pbytes);
            if (!pal)
                return -1;
            copy_slot(BW_VSLOT_TEXPAL, PAL_SPACE, poff, pal, pbytes);
        }
    }
"""
    helpers = """static u8 *ctr_tex_span(int kind, u32 space, u32 off, u32 size)
{
    u32 length = 0;
    if (off >= space || size > space - off)
        return NULL;
    /* The bank map is in 8 KiB pieces. A texture wholly within one
     * piece doesn't need bw_vram_slot to walk the rest of the bank. */
    if (size <= 0x2000u - (off & 0x1fffu))
        return bw_vram_slot(kind, off, NULL);
    u8 *p = bw_vram_slot(kind, off, &length);
    return length >= size ? p : NULL;
}

static u8 *ctr_tex_workspace(unsigned bank, u32 need)
{
    static u8 *buffer[2];
    static u32 capacity[2];
    if (need > capacity[bank]) {
        u8 *next = realloc(buffer[bank], need);
        if (!next)
            return NULL;
        buffer[bank] = next;
        capacity[bank] = need;
    }
    return buffer[bank];
}

/* One-based chain links survive realloc. Compare both keys on a hit. */
static u32 ctr_store_head[256], ctr_frame_head[256];
static unsigned ctr_bucket(u32 tex, u32 pal)
{
    return ((tex ^ (tex >> 16) ^ (pal * 0x9e3779b9u)) * 0x85ebca6bu) >> 24;
}

"""
    old_tail = source[source.index("    /* what the decode depends on:"):
                      source.index("/* The hash of the texture lookup()")]
    tail = "".join(line for line in old_tail.splitlines(keepends=True)
                   if line.strip() not in ("free(texel);", "free(pal);"))
    edit(file,
         (alloc, fetch), (old_tail, tail),
         ("static void store_clear(void)", helpers + "static void store_clear(void)"),
         ("typedef struct TexStore {", "typedef struct TexStore {\n    u32 ctr_next;"),
         ("typedef struct TexCacheEntry {", "typedef struct TexCacheEntry {\n    u32 ctr_next;"),
         ("    g_n_store = 0;", "    g_n_store = 0;\n    memset(ctr_store_head, 0, sizeof ctr_store_head);"),
         ("    g_hw.n_cache = 0;", "    g_hw.n_cache = 0;\n    memset(ctr_frame_head, 0, sizeof ctr_frame_head);"),
         ("0xCBF29CE484222325ull ^ tp", "0xCBF29CE484222325ull ^ key_tex"),
         ("""    for (i = 0; i < g_n_store; i++) {
        TexStore *s = &g_store[i];""",
          """    const unsigned bucket = ctr_bucket(key_tex, key_pal);
    for (i = ctr_store_head[bucket]; i; i = g_store[i-1].ctr_next) {
        TexStore *s = &g_store[i-1];"""),
         ("        s->key_tex = key_tex;", """        s->ctr_next = ctr_store_head[bucket];
        ctr_store_head[bucket] = g_n_store;
        s->key_tex = key_tex;"""),
         ("""    for (i = 0; i < g_hw.n_cache; i++) {
        e = &g_hw.cache[i];""",
          """    const unsigned bucket = ctr_bucket(key_tex, key_pal);
    for (i = ctr_frame_head[bucket]; i; i = g_hw.cache[i-1].ctr_next) {
        e = &g_hw.cache[i-1];"""),
         ("    e->key_tex = key_tex;", """    e->ctr_next = ctr_frame_head[bucket];
    ctr_frame_head[bucket] = g_hw.n_cache;
    e->key_tex = key_tex;"""),
         # Skip desktop bad-matrix diagnostics and command counting, keeping
         # the ordinary G3D trace counters and FIFO framing intact.
         ("    g_ops_frame[op & 0xFFu]++;", """#ifndef BLACK3DS_GX_DEBUG
    exec_cmd(op, par);
    return;
#endif
    g_ops_frame[op & 0xFFu]++;"""),
         ("    g_ring[g_ring_n++ & 63u] = ((unsigned long long)g_ring_src << 32) | w;",
          """#ifdef BLACK3DS_GX_DEBUG
    g_ring[g_ring_n++ & 63u] = ((unsigned long long)g_ring_src << 32) | w;
#endif"""),
         ("    u32 n = g3d_gx_param_count(op);\n\n    if (g_tr.on)",
          "    const u32 n = 0; /* run_cmd ignores n, framing already counted it */\n\n    if (g_tr.on)"),
         ("    adjust_viewport();\n    if (!g_hw.in_list)",
          "    if (g_hw.vtx_adjusted != g_hw.geom.n_verts) adjust_viewport();\n    if (!g_hw.in_list)"))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
