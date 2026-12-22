"""Check the field prefetch gate against a temporary Eidos checkout, no game data."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
base = Path(os.environ.get("EIDOS_SOURCE", here.parents[2] / ".tools/eidos")).resolve() / "sdk"
driver = r"""
#include <assert.h>
#include <errno.h>
#include "fs.c"
static int starts, beside;
const char *bw_data_root(void) { return "data"; }
int bw_thread_beside(void) { return beside; }
void bw_shared_lock(void) {}
void bw_shared_unlock(void) {}
void ctr_event(const char *stage,unsigned id,unsigned value) {}
void ctr_sprint_start(const char *root)
{
    assert(!strcmp(root,"data") && !ctr_sprint_pending);
    ++starts;
    errno=EIO;
}

static void reset(int old)
{
    assert(!ctr_sprint_pending);
    ctr_sprint_old=old;
    starts=sprint_requested=0;
    errno=ERANGE;
}

static void started(void)
{
    assert(starts==1 && !ctr_sprint_pending && errno==ERANGE);
    ctr_prefetch_overlay(21);
    ctr_prefetch_overlay(73);
    assert(!ctr_sprint_displayed(1,1) && starts==1);
}

int main(void)
{
    reset(0);
    ctr_prefetch_overlay(21);
    started();

    reset(1);
    beside=1;
    ctr_prefetch_overlay(21);
    beside=0;
    assert(!starts && !ctr_sprint_pending);
    ctr_prefetch_overlay(21);
    assert(!ctr_sprint_displayed(0,1) && !ctr_sprint_pending);
    ctr_prefetch_overlay(21);
    /* Continue loads field code at update 1357. A display before the
     * wide view at update 1524 must not trigger the worker. */
    for (int i=1357;i<1524;++i) assert(!ctr_sprint_displayed(1,0));
    assert(!starts && ctr_sprint_displayed(1,1));
    started();

    reset(1);
    ctr_prefetch_overlay(21);
    for (int i=1;i<180;++i) assert(!ctr_sprint_displayed(1,0));
    assert(!starts && ctr_sprint_displayed(1,0));
    started();

    for (int id=73;id<=81;++id) if (id!=74) {
        reset(1);
        ctr_prefetch_overlay(21);
        assert(!starts && ctr_sprint_pending);
        ctr_prefetch_overlay(id);
        started();
    }
    puts("Field preload passed immediate, deferred, unload, narrow and encounter starts.");
}
"""

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    sdk = work / "sdk"
    sdk.mkdir()
    for name in ("fs.c", "mi_dma.c", "dsmem.c", "vfs.c", "mem_fast.c"):
        shutil.copyfile(base / name, sdk / name)
    for script in (here.parent / "perf.py", here / "patch.py", here / "sound.py",
                   here / "share.py", here / "haven.py", here / "sprint.py"):
        subprocess.run([sys.executable, "-B", script, work], check=True)
    subprocess.run([os.getenv("CC", "gcc"), "-std=gnu11", "-O1", "-D__3DS__",
                    "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    "-I", sdk, "-I", base, "-I", here.parents[1], "-x", "c", "-", "-o", work / "gate"],
                   input=driver, text=True, check=True)
    env = dict(os.environ)
    env.pop("EIDOS_NO_FILE_CACHE", None)
    subprocess.run([work / "gate"], cwd=work, env=env, check=True)
