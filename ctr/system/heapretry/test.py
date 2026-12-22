"""Game allocations retry while memory can be freed, and stop after that."""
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
#include <stdlib.h>
#include <string.h>
static int fail, room, asked;
static void *test_malloc(size_t n) { return fail ? NULL : (malloc)(n); }
#define malloc(n) test_malloc(n)
#include "os_alloc.c"
int ctr_make_room(void) { ++asked; if (!room) return 0; if (!--room) fail = 0; return 1; }
int main(void)
{
    void *p = OS_AllocFromHeap(4, NULL, 100);
    assert(p && !asked); bw_aligned_free(p);
    fail = 1; room = 3;
    p = OS_AllocFromHeap(4, NULL, 100);
    assert(p && asked == 3); memset(p, 1, 100); bw_aligned_free(p);
    fail = 1; room = 1; asked = 0;
    p = bw_block_alloc(100, 32);
    assert(p && asked == 1 && ((uintptr_t)p + 0x1c) % 32 == 0); bw_block_free(p);
    fail = 1; asked = 0;
    assert(!bw_block_alloc(100, 4) && asked == 1);
    assert(!OS_AllocFromHeap(4, NULL, 100) && asked == 2);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "sdk").mkdir()
    target = tmp / "sdk/os_alloc.c"
    shutil.copyfile(root / "sdk/os_alloc.c", target)
    for _ in range(2):
        subprocess.run([sys.executable, "-B", here / "patch.py", tmp], check=True)
    assert target.read_text(encoding="utf-8").count("ctr_game_malloc(") == 3
    (tmp / "sdk/test.c").write_text(TEST)
    subprocess.run(["gcc", "-m32", "-O2", "-I" + str(root / "sdk"), tmp / "sdk/test.c", "-o", tmp / "test"], check=True)
    subprocess.run([tmp / "test"], check=True)
print("game allocations: retried while memory could be freed, then failed cleanly")
