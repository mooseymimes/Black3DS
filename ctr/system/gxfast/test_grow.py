"""Lists that find no memory: no face may refer to a corner that is not there.

EIDOS_SOURCE names an unpatched Eidos checkout. No game data is needed.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
root = Path(os.environ.get("EIDOS_SOURCE", here.parents[2] / ".tools/eidos")).resolve()
TEST = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static size_t limit = (size_t)-1;
static int room, asked, refused;
static void *test_realloc(void *p, size_t n)
{
    if (n > limit) { ++refused; return NULL; }
    return (realloc)(p, n);
}
#define realloc(p, n) test_realloc(p, n)
#include "gx.c"
int ctr_make_room(void) { ++asked; if (!room) return 0; if (!--room) limit = (size_t)-1; return 1; }

static G3dGeom g;
static G3dGx gx;
static void batch(u32 mode, u32 n)
{
    g3d_gx_exec(&gx, 0x40, &mode);
    for (u32 i = 0; i < n; ++i) { u32 p[2] = {i, i}; g3d_gx_exec(&gx, 0x23, p); }
    g3d_gx_exec(&gx, 0x41, NULL);
}
static void scene(u32 corners)
{
    g.n_verts = g.n_idx = g.n_polys = 0;
    for (u32 i = 0; i < corners; i += 48) batch(i / 48 & 3, 48);
    for (u32 i = 0; i < g.n_polys; ++i)
        for (u32 j = 0; j < g.polys[i].count; ++j)
            assert(g.idx[g.polys[i].first + j] < g.n_verts);
}
int main(void)
{
    g3d_gx_init(&gx, &g);
    scene(9600);
    assert(g.n_verts == 9600);
    const u32 faces = g.n_polys;
    /* The next size is refused: everything that fits stays correct. */
    limit = g.cap_verts * sizeof(G3dVertex);
    const u32 kept = g.cap_verts;
    for (int i = 0; i < 40; ++i) scene(19200);
    assert(g.n_verts == kept && g.cap_verts == kept && g.n_polys >= faces);
    assert(asked && asked < 20 && refused < 40);
    /* Freed pictures make room for the whole scene. */
    room = 2;
    for (int i = 0; i < 40 && g.n_verts != 19200; ++i) scene(19200);
    assert(g.n_verts == 19200 && !room);
    g3d_geom_free(&g);
    /* The start-up size holds a town without another request. */
    g3d_gx_init(&gx, &g);
    ctr_geom_reserve(&g);
    assert(g.cap_verts == CTR_LIST_CORNERS && g.cap_polys == CTR_LIST_FACES && g.cap_idx == CTR_LIST_INDICES);
    G3dVertex *first = g.verts;
    ctr_geom_reserve(&g);
    assert(g.verts == first);
    limit = refused = 0;
    scene(9600);
    assert(g.n_verts == 9600 && g.n_polys == faces && !refused);
    /* Nothing at all: an empty scene. */
    g3d_geom_free(&g);
    scene(9600);
    assert(!g.n_verts && !g.n_polys);
    puts("lists: a town fits from the start, and a full list leaves shapes out instead of misplacing them");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    g3d = tmp / "engine/g3d"
    shutil.copytree(root / "engine/g3d", g3d)
    (g3d / "hw3d.c").unlink()
    for _ in range(2):
        subprocess.run([sys.executable, "-B", here / "patch.py", tmp], check=True)
    (tmp / "test.c").write_text(TEST)
    subprocess.run(["gcc", "-m32", "-O2", "-std=gnu11", "-fwrapv", "-fno-strict-aliasing",
                    "-I" + str(g3d), "-I" + str(root / "sdk"), "-I" + str(root / "engine/g2d"),
                    "-ffunction-sections", "-Wl,--gc-sections", tmp / "test.c", g3d / "mtx.c", "-o", tmp / "test"],
                   check=True)
    subprocess.run([tmp / "test"], check=True, timeout=30)
