"""Normalize the game's LCDC clears and field map pointers for movable RAM."""
from pathlib import Path
import sys


def patch(root):
    source = root / "tools/dsaddr.py"
    s = source.read_text()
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
    new = f'''    # The two LCDC clears in ov020/event_mapchange.c use a shifted literal.
    src = src.replace("(void *)(0x1a << 22)", "(void *)0x06800000u")
    if name.replace(chr(92), "/").endswith("ov174/local_tvt_chara.c"):
        src = _need(src, "extern void MIi_CpuCopy32(int, int, int);", {decl!r})
        src = _need(src, {copy!r}, {split!r})
    elif name.replace(chr(92), "/").endswith("ov174/local_tvt_sys.c"):
        src = _need(src, "MIi_CpuClear32(0,(void *)HW_BG_VRAM,0x40000);", {clear!r})
''' + old
    if new not in s:
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected address rewriter in {source}")
        source.write_text(s.replace(old, new))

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
