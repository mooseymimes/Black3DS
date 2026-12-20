"""Normalize DS display addresses and overlay pointers for movable RAM."""
from pathlib import Path
import sys


def patch(root):
    source = root / "tools/dsaddr.py"
    s = source.read_text()
    # A second spelling of the register-writing brightness helper occurs
    # in the field and menu transitions. It takes the same address argument.
    alias = '("G2x_ChangeBlendBrightness_",)'
    aliases = '("G2x_ChangeBlendBrightness_", "DWCi_WindowG2x_ChangeBlendBrightness_")'
    if aliases not in s:
        if s.count(alias) != 1:
            raise RuntimeError(f"Unexpected brightness aliases in {source}")
        s = s.replace(alias, aliases)
        source.write_text(s)
    # A process table may live in a different overlay from its callbacks.
    # Resolve raw entries only at dispatch, after the target is resident.
    # Never cache the answer back into a table shared between overlays.
    proc = '''#include "procsys.h"
extern void (*bw_ovl_code_entry(u32))(void);
extern void bw_panic(const char *, u32, const char *);
static inline ProcFunc ctr_proc_callback(ProcFunc fn)
{
    if (((uptr)fn >> 24) != 2u) return fn;
    ProcFunc compiled = (ProcFunc)bw_ovl_code_entry((u32)(uptr)fn);
    if (!compiled)
        bw_panic("PROCSYS", (u32)(uptr)fn, "unresolved overlay callback");
    return compiled;
}'''
    old = "    rewrites, residue = analyse(src)\n    if not rewrites:\n"
    # Xtransceiver maps BG to banks A+D. They are consecutive in the DS
    # window but separate in movable RAM. The high page animation can copy
    # 0x3000 bytes starting at 0x1F000, spanning the two banks.
    copy = """    MIi_CpuCopy32(*(int *)((char *)(((struct LocalTvtChara *)b)->tileSrc) + 0x14) + c,
                  d + HW_BG_VRAM, e);"""
    split = """    const NNSG2dCharacterData *tiles = ((struct LocalTvtChara *)b)->tileSrc;
    const u8 *src = (const u8 *)tiles->pRawData + c;
    while (e > 0) {
        int count = 0x20000 - (d & 0x1ffff);
        if (count > e) count = e;
        MIi_CpuCopy32(src, (void *)(0x06000000u + d), count);
        src += count;
        d += count;
        e -= count;
    }"""
    clear = """MIi_CpuClear32(0,(void *)0x06000000u,0x20000);
    MIi_CpuClear32(0,(void *)0x06020000u,0x20000);"""
    decl = '''#include "../arm9/nns_g2d_res_types.h"
extern void MIi_CpuCopy32(const void *, void *, u32);'''
    # The GX loaders give DMA raw DS addresses. Short transfers (including
    # the first fragment of a split texture) use a CPU copy instead. Map
    # its destination one VRAM page at a time, leaving native pointers alone.
    dma = """        MI_DmaCopy32(dmaNo, src, dest, size);
    } else {"""
    cpu_vram = """        MI_DmaCopy32(dmaNo, src, dest, size);
    } else if (((uptr)dest >> 24) == 6u) {
        uptr addr = (uptr)dest;
        while (size) {
            u32 chunk = 0x4000u - (addr & 0x3fffu);
            if (chunk > size) chunk = size;
            MIi_CpuCopy32(src, bw_ds_ptr(addr), chunk);
            src = (const u8 *)src + chunk;
            addr += chunk;
            size -= chunk;
        }
    } else {"""
    # With DMA disabled both async loaders already copy synchronously.
    # Reuse the mapped fallback without changing the enabled DMA path.
    async_cpu = """        MI_DmaCopy32Async(dmaNo, src, dest, size, callback, arg);
    } else {
        MIi_CpuCopy32(src, dest, size);"""
    async_mapped = async_cpu.replace("MIi_CpuCopy32(", "GXi_DmaCopy32(GX_DMA_NOT_USE, ")
    new = f'''    # The two LCDC clears in ov020/event_mapchange.c use a shifted literal.
    src = src.replace("(void *)(0x1a << 22)", "(void *)0x06800000u")
    if name.replace(chr(92), "/").endswith("ov174/local_tvt_chara.c"):
        src = _need(src, "extern void MIi_CpuCopy32(int, int, int);", {decl!r})
        src = _need(src, {copy!r}, {split!r})
    elif name.replace(chr(92), "/").endswith("ov174/local_tvt_sys.c"):
        src = _need(src, "MIi_CpuClear32(0,(void *)HW_BG_VRAM,0x40000);", {clear!r})
    elif name.replace(chr(92), "/").endswith(("arm9/gx_load2d.c", "arm9/gx_load3d.c")):
        if name.endswith("gx_load3d.c"):
            # No static pointer casts here to trigger dsaddr's normal prelude.
            src = PRELUDE_DECL + "\\n" + src
        src = _need(src, {dma!r}, {cpu_vram!r})
        src = _need(src, {async_cpu!r}, {async_mapped!r})
    elif name.replace(chr(92), "/").endswith("arm9/procsys.c"):
        src = _need(src, '#include "procsys.h"', {proc!r})
        for phase in ("init", "main", "end"):
            fn = "proc->data->" + phase
            src = _need(src, fn + "(proc,", "ctr_proc_callback(" + fn + ")(proc,")
    elif name.replace(chr(92), "/").endswith("arm9/nns_g2d_oam_manager.c"):
        src = _need(src, "(void *)(offset + 0x400 + 0x7000000)", "(void *)(0x07000400u + offset)")
        src = _need(src, "(void *)(offset + HW_OAM)", "(void *)(0x07000000u + offset)")
    elif name.replace(chr(92), "/").endswith("arm9/gx_vramcnt.c"):
        for addr, field in (("0x2150E5E", "sub_bg"), ("0x2150E60", "sub_obj")):
            src = _need(src, "disableBankForX_((u16 *)((int)" + addr + "))",
                        "disableBankForX_(&gGXState.vramCnt." + field + ")")
    elif name.replace(chr(92), "/").endswith("ov018/intrude_subdisp.c"):
        src = _need(src, "MIi_CpuClear16(0, HW_DB_BG_PLTT, 2)",
                    "MIi_CpuClear16(0, (void *)HW_DB_BG_PLTT, 2)")
    elif name.replace(chr(92), "/").endswith("ov121/mystery_album.c"):
        # dsaddr recognizes a base followed by an offset, in that order.
        for offset in ("byteOffset", "(u32)CLACT_GetPaletteVramAddress(ui->paletteHandle,ui->screenId)",
                       "CLACT_GetPaletteVramAddress(album->ui->paletteHandle,album->ui->screenId)"):
            for base in ("HW_OBJ_PLTT", "HW_DB_OBJ_PLTT"):
                src = _need(src, "(" + offset + "+" + base + ")", "(" + base + "+" + offset + ")")
    elif name.replace(chr(92), "/").endswith("ov123/gsync_disp.c"):
        src = _need(src, "(void *)(imageProxy.characterBase+0x6400000)",
                    "(void *)(0x06400000u + imageProxy.characterBase)")
    elif name.replace(chr(92), "/").endswith("ov210/zknsearch_main.c"):
        for var, reg in (("ra", "REG_BLDCNT_ADDR"), ("rb", "REG_DB_BLDCNT_ADDR")):
            src = _need(src, "uptr " + var + " = " + reg + ";",
                        "uptr " + var + " = (uptr)(volatile u16 *)" + reg + ";")
    elif name.replace(chr(92), "/").endswith("ov131/p_status.c"):
        # The summary screen hides its palette address behind a local enum
        # variable. Expose the cast to dsaddr so both colors use bw_ds_ptr.
        src = _need(src, "enum {{ BASE=(HW_PLTT_SUB_BG + 0x1c0) }} base=BASE;",
                    "TextPalette *base = (TextPalette *)(HW_PLTT_SUB_BG + 0x1c0);")
    elif name.replace(chr(92), "/").endswith("ov131/p_sta_oam.c"):
        # Make each display register visible to the address rewriter.
        src = _need(src, "*(volatile u32 *)(screen == 0 ? REG_DISPCNT_MAIN : REG_DISPCNT_SUB)",
                    "(screen == 0 ? *(volatile u32 *)REG_DISPCNT_MAIN : *(volatile u32 *)REG_DISPCNT_SUB)")
    elif name.replace(chr(92), "/").endswith("ov131/p_sta_ribbon.c"):
        # vramBase points just beyond the OBJ bank. Translate the address
        # of each row after subtracting its offset, never the end pointer.
        src = PRELUDE_DECL + "\\n" + _need(src, "(void *)(vramBase-(i+1)*0x660)",
                                         "bw_ds_ptr(vramBase-(i+1)*0x660)")
''' + old
    if new not in s:
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected address rewriter in {source}")
        source.write_text(s.replace(old, new))

    source = root / "stubs/ov/patch_ov121_mystery.c"
    s = source.read_text()
    old = "(void *)(size_t)0x04000050u"
    new = "bw_ds_ptr(0x04000050u)"
    if new not in s:
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected display register in {source}")
        source.write_text("extern void *bw_ds_ptr(unsigned int);\n" + s.replace(old, new))

    # The map type table is an array of 21 entries. Overlay annotations
    # only describe the controller pointer in the first row. Normalize
    # the remaining pointers on overlay load, using the game's own table
    # so each map type selects its original set of callback functions.
    source = root / "sdk/overlay_image.c"
    s = source.read_text()
    old = "    (void)ovl_apply_code_pointers(img);"
    new = """    if (d->id == 21 && !bw_ds_identity()) {
        for (unsigned i = 1; i < 21; ++i) {
            u8 *slot = bw_ds_ptr(0x021D373Cu + 0x48u * i);
            u32 addr = bw_rd32(slot);
            if (addr == 0x021D88F8u || addr == 0x021D8AD8u || addr == 0x021D8AECu)
                bw_wr32(slot, (u32)(uintptr_t)bw_ds_ptr(addr));
        }
    }
""" + old
    if new not in s:
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected overlay loader in {source}")
        source.write_text(s.replace(old, new))

    # The battle overlay names a table from ov095 before VRAM bank H
    # is mapped at its LCDC address. Movable mode keeps a stable backing
    # block for each bank, even while CPU address translation is disabled.
    source = root / "sdk/armdata.c"
    s = source.read_text()
    old = "        if (p == NULL && bw_ds_vram_window(n->addr)) {"
    new = """        if (p == NULL && !bw_ds_identity() &&
            n->addr >= 0x06898000u && n->addr < 0x068A0000u) {
            u8 *bank = bw_vram_bank(BW_VRAM_H, NULL);
            if (bank) p = bank + (n->addr - 0x06898000u);
        }
""" + old
    if new not in s:
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected VRAM binding in {source}")
        source.write_text(s.replace(old, new))


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
