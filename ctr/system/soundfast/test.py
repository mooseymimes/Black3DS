"""Host sound differential. Usage: python3 test.py [black3ds-work directory]."""
from pathlib import Path
from tempfile import TemporaryDirectory
import filecmp
import runpy
import os
import shutil
import subprocess
import sys


def run(*args, cwd=None):
    return subprocess.run(args, check=True, cwd=cwd, env=dict(os.environ, BW_DS_IDENTITY="0"))


here = Path(__file__).resolve().parent
base = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path.home() / "black3ds-work"
root = base / "base"
host = base / "test-wide/build"
data = base / "assets/data"
with TemporaryDirectory() as temp:
    work = Path(temp)
    src = work / "sdk/arm7"
    src.mkdir(parents=True)
    old = root / "sdk/arm7/snd_hw.c"
    new = src / old.name
    shutil.copyfile(old, new)
    for name in ("snd_driver.c", "snd.c"):
        shutil.copyfile(old.parent / name, src / name)
    for name in ("mod_net.c", "dsmem.c"):
        shutil.copyfile(root / "sdk" / name, src.parent / name)
    run(sys.executable, here.parents[1] / "memory.py", work)
    run(sys.executable, here / "patch.py", work)
    hooks = runpy.run_path(str(here.parent / "gamefast/patch.py"))
    hooks["registers"](src.parent)
    hooks["translations"](src.parent)
    includes = [src, root / "tests", root / "sdk", old.parent, root / "engine/audio", here.parents[1]]
    cc = ["gcc", "-O3", "-m32", "-std=gnu11", "-fwrapv", "-fsigned-char",
          "-fno-strict-aliasing", "-ftrivial-auto-var-init=zero", "-DBW_ARM7_SND_DRIVER=1",
          *("-I" + str(p) for p in includes)]
    ld = [host / "libeidos.a", "-Wl,--gc-sections", "-lm", "-pthread", "-ldl"]
    control = [src / "snd_driver.c", src.parent / "dsmem.c"]
    run(*cc, "-DCTR_BENCHMARK=1", here / "test_control.c", *control,
        *ld, "-o", work / "control", cwd=work)
    run(work / "control", cwd=work)
    run(*cc, here / "test.c", "-o", work / "diff", cwd=work)
    run(work / "diff", cwd=work)
    # Host-only build above exercises the scalar fallback. Run every
    # remaining comparison with the paired decoder selected on ARM11.
    cc.append("-DCTR_AUDIO_STAGE=1")
    run(*cc, here / "test.c", "-o", work / "staged-diff", cwd=work)
    run(work / "staged-diff", cwd=work)
    run(*cc, here / "test_pairs.c", "-o", work / "pairs", cwd=work)
    run(work / "pairs", cwd=work)
    for mode in ([], ["-DCTR_AUDIO_REFERENCE=1"]):
        run(*cc, *mode, here / "test_benchmark.c", "-o", work / "benchmark", cwd=work)
        run(work / "benchmark", cwd=work)
    run(*cc, here / "test_stage.c", "-o", work / "stage-clock", cwd=work)
    for ratio in ("70", "96", "130", "0"):
        run(work / "stage-clock", ratio, cwd=work)
    run(*cc, here / "test_shared.c", "-o", work / "handoff", cwd=work)
    run(work / "handoff", cwd=work)
    run(work / "handoff", "gain", cwd=work)
    driver = [src / "snd.c", *control]
    run(*cc, new, *driver, root / "tests/test_snd.c", *ld, "-o", work / "suite", cwd=work)
    run(work / "suite", data, cwd=work)
    # Use the production task queue with a pthread standing in for the
    # New 3DS core. A serial run above also checks the missing pool symbol.
    queue = work / "engine/g2d"
    queue.mkdir(parents=True)
    for name in ("par.c", "bg.c"):
        shutil.copyfile(root / "engine/g2d" / name, queue / name)
    (work / "sdk/plat_thread.c").touch()
    run(sys.executable, here.parent / "parallel.py", work)
    pool = [queue / "par.c", here / "pool.c", "-I" + str(root / "engine/g2d")]
    run(*cc, here / "test.c", *pool, *ld, "-o", work / "async-diff", cwd=work)
    run(work / "async-diff", cwd=work)
    run(*cc, "-DCTR_TEST_CALIBRATION", here / "test.c", *pool, *ld, "-o", work / "calibration", cwd=work)
    run(work / "calibration", cwd=work)
    run(*cc, "-DCTR_TEST_SYSTEM", here / "test.c", *pool, *ld, "-o", work / "system", cwd=work)
    run(work / "system", cwd=work)
    run(*cc, new, *driver, root / "tests/test_snd.c", *pool, *ld, "-o", work / "async-suite", cwd=work)
    run(work / "async-suite", data, cwd=work)
    for label, source in (("reference", old), ("optimized", new), ("async", new), ("shared", new)):
        target = work / label
        target.mkdir()
        helpers = pool if label=="async" else ["-DCTR_TEST_SYSTEM", *pool] if label=="shared" else []
        run(*cc, source, *(driver if source == new else []), here / "tracks.c", *helpers,
            *ld, "-o", target / "tracks", cwd=target)
        print(label, flush=True)
        run(target / "tracks", data, cwd=target)
    a = work / "reference/samples.pcm"
    for label in ("optimized","async","shared"):
        assert filecmp.cmp(a, work / label / "samples.pcm", shallow=False), label+" PCM differs"
    print(f"All {a.stat().st_size // 4:,} stereo frames matched in serial, dedicated and shared modes.")
