"""Exercise generated GX loaders against separate host pages, using build.sh's workspace."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def function(text, name):
    bodies = re.findall(rf"^(?:static inline )?void {name}\([^;{{]*\)\s*\{{.*?^\}}",
                        text, re.MULTILINE | re.DOTALL)
    if len(bodies) != 1:
        raise ValueError(f"Expected one definition of {name}")
    return bodies[0]


def check(workspace, unit, loader):
    source = (workspace / "build/dsaddr/game/arm9" / unit).read_text()
    generated = "\n".join(function(source, name)
                          for name in ("GXi_DmaCopy32", "GXi_DmaCopy32Async", loader))
    harness = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uintptr_t uptr;
typedef void (*MIDmaCallback)(void *);
#define GX_DMA_NOT_USE UINT32_MAX
static u32 GXi_DmaId = 3, dma_calls, maps;
static u8 pixels[64], pages[3][0x4000 + 16];
#if TEXTURE
static struct { uptr texLCDCBlk1, texLCDCBlk2, szTexBlk1; }
    sClrImg = {0x06800000, 0x06840000, 0x20000};
#else
static struct { uptr bgExtPlttLCDCBlk, bgExtPlttLCDCOffset; }
    sSubBGExtPltt = {0x06840000, 0};
#endif
void *bw_ds_ptr(u32 addr) {
    ++maps;
    switch (addr & ~0x3fffu) {
    case 0x0681c000: return pages[0] + (addr & 0x3fff);
    case 0x06840000: return pages[1] + (addr & 0x3fff);
    case 0x06844000: return pages[2] + (addr & 0x3fff);
    default: assert(0); return NULL;
    }
}
static void MIi_CpuCopy32(const void *src, void *dst, u32 size) {
    assert(((uptr)dst >> 24) != 6u && "untranslated DS address");
    memcpy(dst, src, size);
}
static void MI_DmaCopy32(u32 channel, const void *src, void *dst, u32 size) {
    assert(channel == 3 && src == pixels && (uptr)dst == 0x06840000 && size == 64);
    ++dma_calls;
}
static void MI_DmaCopy32Async(u32 channel, const void *src, void *dst, u32 size,
                             MIDmaCallback callback, void *arg) {
    assert(channel == 3 && src == pixels + 16 && (uptr)dst == 0x06840000);
    assert(size == 48 && !callback && !arg);
    ++dma_calls;
}
""" + generated + r"""
int main(void) {
    for (int i = 0; i < 64; ++i) pixels[i] = i + 1;
#if TEXTURE
    /* A 16-byte tail in bank A goes to the CPU even with DMA enabled.
       The remaining 48 bytes must reach the DMA engine for bank C. */
    GX_LoadTex(pixels, 0x1fff0, 64);
    assert(maps == 1 && !memcmp(pages[0] + 0x3ff0, pixels, 16));
#else
    GX_LoadBGExtPltt(pixels + 16, 0, 48);
    assert(maps == 0);
#endif
    GXi_DmaCopy32(3, pixels, (void *)0x06840000, 64);
    assert(dma_calls == 2);
    GXi_DmaId = GX_DMA_NOT_USE;
    maps = 0;
#if TEXTURE
    GX_LoadTex(pixels, 0x23ff0, 64);
#else
    GX_LoadBGExtPltt(pixels, 0x3ff0, 64);
#endif
    assert(maps == 2 && !memcmp(pages[1] + 0x3ff0, pixels, 16));
    assert(!pages[1][0x4000] && !memcmp(pages[2], pixels + 16, 48));
    u8 native[64];
    GXi_DmaCopy32Async(GXi_DmaId, pixels, native, 64, NULL, NULL);
    GXi_DmaCopy32Async(GXi_DmaId, pixels, (void *)0x06844000, 0, NULL, NULL);
    assert(!memcmp(native, pixels, 64) && maps == 2 && dma_calls == 2);
}
"""
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / loader
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Werror", "-O2",
                        f"-DTEXTURE={int(loader == 'GX_LoadTex')}", "-x", "c", "-", "-o", exe],
                       input=harness, text=True, check=True)
        subprocess.run([exe], cwd=temp, check=True)
    print(f"{loader} passed for CPU, DMA, disjoint pages and native buffers")


if __name__ == "__main__":
    check(Path(sys.argv[1]), "gx_load3d.c", "GX_LoadTex")
    check(Path(sys.argv[1]), "gx_load2d.c", "GX_LoadBGExtPltt")
