"""Compare the patched texture decoder with the original on every format.

EIDOS_SOURCE names an unpatched Eidos checkout. No game data is needed.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import patch as texfast

here = Path(__file__).resolve().parent
source = Path(os.environ.get("EIDOS_SOURCE", here.parents[2] / ".tools/eidos")).resolve()
driver = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "g3d.h"
int old_decode(G3dTexture *,u32,u32,u32,const u8 *,u32,const u8 *,u32,int);
void old_free(G3dTexture *);
static unsigned recolors,asked;
struct AvatarLook;
static int player(const u16 *pal) { return (pal[1]&7)==3; }
int avatar_recolor(const u8 *idx,int w,int h,const u16 *pal,int clear,const struct AvatarLook *look,u8 *rgba)
{
    if (!player(pal)) return 0;
    ++recolors;
    for (int i=0;i<w*h;++i) if (idx[i]==5) rgba[4*i]^=0x80;
    return 1;
}
int avatar_known(const u16 *pal) { ++asked; return player(pal); }
static unsigned seed=7;
static unsigned rnd(void) { return seed=seed*1664525u+1013904223u, seed>>8; }
int main(void)
{
    static u8 texel[1<<19],pal[1024];
    unsigned long long compared=0;
    for (unsigned k=0;k<6000;++k) {
        u32 format=1+k%7,w=8u<<rnd()%6,h=8u<<rnd()%6;
        if (k>=5600) { w=1+rnd()%40; h=1+rnd()%40; } /* odd sizes reach every tail */
        for (unsigned i=0;i<sizeof pal;++i) pal[i]=rnd();
        u32 size=g3d_texture_byte_size(format,w,h)+4,colors=rnd()%5 ? 512 : rnd()%70;
        for (unsigned i=0;i<size;++i) texel[i]=rnd();
        const u8 *p=rnd()%40 ? pal : NULL;
        int clear=rnd()&1,shift=k&1; /* the source need not be aligned */
        G3dTexture a,b;
        int x=old_decode(&a,format,w,h,texel+shift,size-shift,p,colors,clear);
        int y=g3d_texture_decode(&b,format,w,h,texel+shift,size-shift,p,colors,clear);
        assert(x==y && a.width==b.width && a.height==b.height && a.format==b.format);
        if (x) continue;
        assert(!memcmp(a.rgba,b.rgba,w*h*4));
        compared+=w*h;
        old_free(&a);
        g3d_texture_free(&b);
    }
    assert(recolors && asked>recolors/2);
    G3dTexture t;
    assert(g3d_texture_decode(&t,3,8,8,texel,31,pal,32,0)==-1);
    clock_t s=clock();
    for (int i=0;i<400;++i) { old_decode(&t,1+i%4,128,128,texel,16384,pal,512,1); old_free(&t); }
    clock_t m=clock();
    for (int i=0;i<400;++i) { g3d_texture_decode(&t,1+i%4,128,128,texel,16384,pal,512,1); g3d_texture_free(&t); }
    clock_t e=clock();
    printf("%llu texels identical across seven formats, %u player pictures. Host time %.1fx less.\n",
           compared,recolors,(double)(m-s)/(double)(e-m ? e-m : 1));
}
"""


def main(work):
    root = work / "eidos"
    for name in ("engine/g3d", "engine/avatar"):
        shutil.copytree(source / name, root / name)
    old = (root / "engine/g3d/texture.c").read_text()
    assert "tf_decode" not in old, "the source must be unpatched"
    (root / "engine/g3d/old.c").write_text(old)
    texfast.patch(root)
    once = (root / "engine/g3d/texture.c").read_text()
    texfast.patch(root)
    assert once == (root / "engine/g3d/texture.c").read_text() and "int avatar_known(" in (
        root / "engine/avatar/avatar.c").read_text()
    (root / "driver.c").write_text(driver)
    flags = ["-std=gnu11", "-O2", "-w", "-I", root / "engine/g3d", "-I", root, "-I", source, "-I", source / "engine",
             "-I", source / "sdk", "-I", here.parents[1], "-ffunction-sections", "-fdata-sections"]
    for extra in ((), ("-fsanitize=address,undefined", "-fno-sanitize-recover=all")):
        subprocess.run(["gcc", *flags, *extra, "-Dg3d_texture_decode=old_decode", "-Dg3d_texture_free=old_free",
                        "-Dg3d_texture_byte_size=old_size", "-Dg3d_bgr555=old_bgr", "-c", root / "engine/g3d/old.c",
                        "-o", work / "old.o"], check=True)
        subprocess.run(["gcc", *flags, *extra, "-Wl,--gc-sections", root / "driver.c", root / "engine/g3d/texture.c",
                        work / "old.o", "-o", work / "driver"], check=True)
        print(subprocess.run([work / "driver"], check=True, capture_output=True, text=True).stdout.strip())


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
