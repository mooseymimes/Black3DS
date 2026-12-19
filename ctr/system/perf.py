"""Apply the ARM11 SDK fast paths to a private, freshly staged Eidos tree."""
from pathlib import Path
import sys


def patch(root: Path) -> None:
    def edit(name, *changes):
        path = root / "sdk" / name
        source = path.read_text(encoding="utf-8")
        for before, after in changes:
            if source.count(before) != 1:
                raise RuntimeError(f"Unexpected Eidos revision in {path}: {before!r}")
            source = source.replace(before, after)
        path.write_text(source, encoding="utf-8")

    # A DMA can cross bank boundaries, unmapped pages and LCDC aliases.
    # Translate once per 16 KiB DS page. Preserve transfer order on overlap,
    # keep unusual address controls and register accesses on the SDK path.
    run = "static void bw_dma_run(uintptr_t src, uintptr_t dest, u32 ctrl)"
    edit("mi_dma.c",
         (run, """static int ctr_dma_direct(uintptr_t a, size_t bytes)
{
    /* The caller passes a real pointer, or a banked DS address. */
    if (a >= 0x08000000u || (a < 0x01000000u && bytes <= 0x01000000u - a))
        return 1;
    return a >= 0x06000000u && a < 0x07000000u && bytes <= 0x07000000u - a
        && !bw_ds_registered((u32)a, (u32)bytes);
}

static void ctr_dma_span(u8 *d, const u8 *s, u32 bytes, u32 unit, int fill)
{
    if (!d)
        return; /* unmapped destination */
    if (!s) {
        memset(d, 0, bytes);
        return;
    }
    if ((uintptr_t)d - (uintptr_t)s >= (fill ? unit : bytes)
        && (uintptr_t)s - (uintptr_t)d >= bytes) {
        if (!fill) {
            memcpy(d, s, bytes);
        } else if (unit == 4u) {
            u32 value;
            memcpy(&value, s, 4);
            if (!value) {
                memset(d, 0, bytes);
            } else {
                for (u32 i = 0; i < bytes; i += 4u)
                    memcpy(d + i, &value, 4);
            }
        } else {
            u16 value;
            memcpy(&value, s, 2);
            for (u32 i = 0; i < bytes; i += 2u)
                memcpy(d + i, &value, 2);
        }
        return;
    }
    /* An overlapping DMA can repeat its own earlier writes. */
    for (u32 i = 0; i < bytes; i += unit)
        memmove(d + i, s + (fill ? 0 : i), unit);
}

static void ctr_dma_pages(uintptr_t src, uintptr_t dst, u32 bytes, u32 unit, int fill)
{
    const int sv = src >> 24 == 6u, dv = dst >> 24 == 6u;
    while (bytes) {
        u32 n = bytes;
        if (dv && n > 0x4000u - (dst & 0x3fffu))
            n = 0x4000u - (dst & 0x3fffu);
        if (sv && !fill && n > 0x4000u - (src & 0x3fffu))
            n = 0x4000u - (src & 0x3fffu);
        u8 *d = dv ? bw_ds_try_ptr((u32)bw_dma_lcdc_fold(dst)) : (void *)dst;
        const u8 *s = sv ? bw_ds_try_ptr((u32)bw_dma_lcdc_fold(src)) : (void *)src;
        ctr_dma_span(d, s, n, unit, fill);
        dst += n;
        if (!fill)
            src += n;
        bytes -= n;
    }
}

""" + run),
         ("""    d = (u8 *)bw_dma_pointer(dest);
    s = (const u8 *)bw_dma_pointer(src);

    if (count == 0) {
        count = 0x200000u;          /* 0 means the maximum */
    }""",
          """    if (count == 0)
        count = 0x200000u;
    const int forward = ds == (intptr_t)unit && (ss == (intptr_t)unit || ss == 0);
    const u32 bytes = unit * count;
    if (forward && (src >> 24 == 6u || dest >> 24 == 6u)
        && ((src | dest) & (unit - 1u)) == 0
        && ctr_dma_direct(src, ss ? bytes : unit) && ctr_dma_direct(dest, bytes)) {
        ctr_dma_pages(src, dest, bytes, unit, ss == 0);
        return;
    }
    d = (u8 *)bw_dma_pointer(dest);
    s = (const u8 *)bw_dma_pointer(src);"""),
         ("""    for (i = 0; i < count; i++) {
        memmove(d, s, unit);""",
          """    if (forward) {
        ctr_dma_span(d, s, bytes, unit, ss == 0);
        return;
    }
    for (i = 0; i < count; i++) {
        memmove(d, s, unit);"""))

    # DMA synchronizes all register hooks before starting. Their widths are
    # always 1, 2 or 4. Avoid a pair of out-of-line memcmp/memcpy calls for
    # each unchanged register. Preserve the second pass if a hook ran.
    edit("dsmem.c",
         ("void bw_io_sync(void)\n{\n    int i;",
          "void bw_io_sync(void)\n{\n    int i, changed = 0;"),
         ("""        u32 before;

        if (memcmp(io_byte(h.off), &g_io_synced[h.off], h.width) == 0) {
            continue;
        }
        before = io_get(&g_io_synced[h.off], h.width);
        memcpy(&g_io_synced[h.off], io_byte(h.off), h.width);
        h.fn(io_addr_of_index(h.off), before, io_get(io_byte(h.off), h.width));
        memcpy(&g_io_synced[h.off], io_byte(h.off), h.width);
    }""",
          """        const u32 before = io_get(&g_io_synced[h.off], h.width);
        const u32 now = io_get(io_byte(h.off), h.width);

        if (before == now)
            continue;
        changed = 1;
        io_put(&g_io_synced[h.off], h.width, now);
        h.fn(io_addr_of_index(h.off), before, now);
        io_put(&g_io_synced[h.off], h.width, io_get(io_byte(h.off), h.width));
    }
    if (!changed)
        return;"""),
         # The first call sees every new bank byte. A DMA sync may then
         # observe more changed register bytes for the same mapping.
         ("    (void)new_value;\n    bw_vram_remap();",
          "    (void)new_value;\n    vram_current();"))

    # A data path without overlays is always the root plus the name, even
    # on a miss. bw_data_exists still performs its own existence check.
    edit("vfs.c",
         ("    size_t need = strlen(root) + 1 + strlen(rel) + 1;",
          """    size_t a = strlen(root), b = strlen(rel);
    size_t need = a + 1 + b + 1;"""),
         ("""    if (snprintf(out, out_size, "%s/%s", root, rel) >= (int)out_size) {
        return -1;
    }""",
          """    memcpy(out, root, a);
    out[a] = '/';
    memcpy(out + a + 1, rel, b + 1);"""),
         ("    int layer = bw_vfs_file_layer(rel);",
          """    if (!bw_mod_count())
        return join(out, out_size, bw_data_root(), rel);
    int layer = bw_vfs_file_layer(rel);"""))

    # Only the game token accesses the FS on 3DS (bw_thread_beside() == 0).
    # Keep resolved short filenames until the table changes. Long paths and
    # unlisted IDs continue to use the full SDK resolver.
    edit("fs.c",
         ("static int  g_tables_tried;", """static int  g_tables_tried;
static char ctr_names[512][16];"""),
         ("    free(g_fnt);", """    free(g_fnt);
    memset(ctr_names, 0, sizeof(ctr_names));"""),
         (r"""    buf[at] = '\0';
    ndirs = fnt_dir_count();""", r"""    if (file_id < 512u && ctr_names[file_id][0]) {
        const size_t n = strlen(ctr_names[file_id]) + 1u;
        if (n > out_size)
            return -1;
        memcpy(out, ctr_names[file_id], n);
        return 0;
    }
    buf[at] = '\0';
    ndirs = fnt_dir_count();"""),
         ("            memcpy(out, buf + at, sizeof(buf) - at);",
          """            if (file_id < 512u && sizeof(buf) - at <= sizeof(ctr_names[0]))
                memcpy(ctr_names[file_id], buf + at, sizeof(buf) - at);
            memcpy(out, buf + at, sizeof(buf) - at);"""),
         # Avoid a malloc/free pair per open of a short archive name.
         ("    BwFsRecord *rec;", """    BwFsRecord *rec;
    char short_name[16];"""),
         ("    if (rel != NULL && (copy = (char *)malloc(strlen(rel) + 1)) != NULL) {",
          """    const int small = rel && strlen(rel) < sizeof(s->short_name);
    if (rel && !small && (copy = (char *)malloc(strlen(rel) + 1)) != NULL) {"""),
         ("""            s->rel = copy;
            s->rec = copy != NULL ? r : NULL;""",
          """            s->rel = small ? strcpy(s->short_name, rel) : copy;
            s->rec = s->rel != NULL ? r : NULL;"""),
         ("    rel = s->rel;", "    rel = s->rel == s->short_name ? NULL : s->rel;"),
         # Black has 107 sub-32 KiB archives that fit within the same 1 MiB
         # byte limit. Never fetch a whole file if there is no room for it.
         ("#define KEEP_MAX        96u", "#define KEEP_MAX        128u"),
         ("        if (may && end > 0 && flen <= KEEP_MAX_FILE",
          """        if (may && end > 0 && flen <= KEEP_MAX_FILE
            && g_nkept < KEEP_MAX && flen <= KEEP_MAX_BYTES - g_kept_bytes"""),
         # Larger archives revisit the NARC header and member offsets on
         # each open. Tie a 4 KiB prefix to each reusable read-only stream.
         ("    int   busy;\n} OpenFile;", """    int   busy;
    u32 prefix_size;
    u8 prefix[4096];
} OpenFile;"""),
         ("        o->end = end;", """        o->end = end;
        o->prefix_size = 0;"""),
         ("/* FS_ReadFile: bytes read (short at the end of the window), or -1. */",
          """static int ctr_read_prefix(BwFsSlot *s, u32 pos, void *dst, u32 len)
{
    if (pos >= sizeof(g_open[0].prefix) || len > sizeof(g_open[0].prefix) - pos)
        return 0;
    for (u32 i = 0; i < OPEN_MAX_IDLE; ++i) {
        OpenFile *o = &g_open[i];
        if (o->fp != s->fp)
            continue;
        if (!o->prefix_size) {
            const u32 n = o->end < sizeof(o->prefix) ? o->end : sizeof(o->prefix);
            s->at_ok = 0;
            if (fseek(o->fp, 0, SEEK_SET) || fread(o->prefix, 1, n, o->fp) != n)
                return 0;
            s->at = o->prefix_size = n;
            s->at_ok = 1;
        }
        if (pos + len > o->prefix_size)
            return 0;
        memcpy(dst, o->prefix + pos, len);
        return 1;
    }
    return 0;
}

/* FS_ReadFile: bytes read (short at the end of the window), or -1. */"""),
         ("        got = (size_t)len;\n    } else {",
          """        got = (size_t)len;
    } else if (ctr_read_prefix(s, r->base + r->pos, dst, (u32)len)) {
        got = (size_t)len;
    } else {"""))

    # This form compiles to ARM load/store multiple instructions. Keep the
    # SDK's ascending-copy semantics on overlap, and newlib on small tails.
    edit("mem_fast.c",
         ("    return memmove(dest, src, n);",
          """    if (n >= 32u && (((uintptr_t)dest | (uintptr_t)src) & 3u) == 0u
        && (uintptr_t)src - (uintptr_t)dest >= n) {
        typedef struct __attribute__((may_alias)) { uint32_t word[8]; } Block;
        Block *d = dest;
        const Block *s = src;
        do {
            *d++ = *s++;
            n -= sizeof(Block);
        } while (n >= sizeof(Block));
        if (n)
            memmove(d, s, n);
        return dest;
    }
    return memmove(dest, src, n);"""))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
