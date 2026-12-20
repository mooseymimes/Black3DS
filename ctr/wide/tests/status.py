"""Run the generated status-screen memory accesses against isolated host buffers.

Pass the private workspace printed by build.sh. No game files leave that tree
except for the test snippets compiled in a temporary directory.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def extract(source, pattern):
    hits = re.findall(pattern, source, re.MULTILINE | re.DOTALL)
    if len(hits) != 1 or "bw_ds_ptr(" not in hits[0]:
        raise ValueError(f"Expected one mapped access matching {pattern}")
    return hits[0]


def check(workspace):
    build = workspace / "build"
    status = build / "ovl/boot/src/src/game/ov131"
    palette = extract((status / "p_status.c").read_text(),
                      r"enum \{ COLOR=0x4e59 \}.*?->shadowColor=0x6a52;")
    display = extract((status / "p_sta_oam.c").read_text(),
                      r"bits = [^\n]+ & 0x00300010;")
    ribbon = extract((status / "p_sta_ribbon.c").read_text(),
                     r"BMP_CreateFromVram\(([^,]+),0x11,3,")
    copy = extract((build / "dsaddr/game/arm9/gx_load2d.c").read_text(),
                   r"^static inline void GXi_DmaCopy32\(.*?^\}")
    harness = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uintptr_t uptr;
typedef struct { uint16_t other[9], fontColor, shadowColor; } TextPalette;
enum { HW_PLTT_SUB_BG = 0x05000400, REG_DISPCNT_MAIN = 0x04000000,
       REG_DISPCNT_SUB = 0x04001000 };
#define GX_DMA_NOT_USE UINT32_MAX
static TextPalette palette;
static u32 regs[] = { 0x200010, 0x100010 };
static u8 pages[2][0x4000 + 16];
static u32 last, dma_calls;
static void *bw_ds_ptr(u32 address) {
    last = address;
    if (address == 0x050005c0) return &palette;
    if (address == REG_DISPCNT_MAIN) return regs;
    if (address == REG_DISPCNT_SUB) return regs + 1;
    assert(address >= 0x06418000 && address < 0x06420000);
    return &pages[(address >> 14) & 1][address & 0x3fff];
}
static void MI_DmaCopy32(u32 channel, const void *src, void *dst, u32 size) {
    assert(channel == 1 && src && (uptr)dst == 0x06418000 && size == 64);
    ++dma_calls;
}
#define MIi_CpuCopy32(source, destination, size) memcpy(destination, source, size)
""" + copy + r"""
int main(void) {
    """ + palette + r"""
    assert(last == 0x050005c0 && palette.fontColor == 0x4e59 && palette.shadowColor == 0x6a52);
    for (int screen = 0; screen < 2; ++screen) {
        u32 bits;
        """ + display + r"""
        assert(bits == regs[screen]);
    }
    uptr vramBase = 0x06420000;
    for (int i = 0; i < 4; ++i) {
        void *row = """ + ribbon + r""";
        assert(row == pages[1] + 0x4000 - (i + 1) * 0x660);
    }
    u8 tile[64], buf[32];
    for (int i = 0; i < 64; ++i) tile[i] = i + 1;
    GXi_DmaCopy32(1, tile, (void *)0x0641fff0, 16);
    assert(!memcmp(pages[1] + 0x3ff0, tile, 16));
    GXi_DmaCopy32(1, tile, (void *)0x0641bff0, 32);
    assert(!memcmp(pages[0] + 0x3ff0, tile, 16) && !pages[0][0x4000]);
    assert(!memcmp(pages[1], tile + 16, 16));
    GXi_DmaCopy32(GX_DMA_NOT_USE, tile, (void *)0x06418000, 64);
    assert(!memcmp(pages[0], tile, 64));
    GXi_DmaCopy32(1, tile, buf, sizeof buf);
    assert(!memcmp(buf, tile, sizeof buf));
    GXi_DmaCopy32(1, tile, (void *)0x06418000, 64);
    assert(dma_calls == 1);
}
"""
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / "status"
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Werror", "-O2", "-x", "c",
                        "-", "-o", exe], input=harness, text=True, check=True)
        subprocess.run([exe], cwd=temp, check=True)
    print("Status palette, display registers, ribbon rows and OBJ transfers passed")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
