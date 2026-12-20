"""Compare dual-screen native menu textures to pristine Eidos, without a ROM.

From the port root under Linux or WSL:
    python3 -B ctr/system/lcdfast/test_native.py
    SANITIZE=1 python3 -B ctr/system/lcdfast/test_native.py

EIDOS_SOURCE may point at a clean Eidos checkout instead of .tools/eidos.
One process runs the original g2d_hw_render and pipes reference RGBA pairs
to the native test. Its CPU sampler models the prepared GPU layers at DS
resolution, including selective uploads. It does not test GPU rasterization,
output scaling or the physical displays.
"""
from os import environ
from pathlib import Path
import runpy
import shutil
import subprocess
from tempfile import TemporaryDirectory

here = Path(__file__).resolve().parent
ctr = here.parents[1]
base = Path(environ.get("EIDOS_SOURCE", ctr.parent / ".tools/eidos")).resolve()
original = base / "engine/g2d"
units = "bg.c bg_affine.c affine.c compose.c window.c resources.c".split()

with TemporaryDirectory() as path:
    tmp = Path(path)
    staged = tmp / "engine/g2d"
    shutil.copytree(original, staged)
    for script in [ctr / "present/fast/patch.py", ctr / "system/capture.py", here / "patch.py"]:
        runpy.run_path(str(script))["patch"](tmp)
    for src in (original, staged):
        exe = tmp / ("reference" if src == original else "native")
        flags = ["-DNATIVE_TEST"] if src == staged else []
        if environ.get("SANITIZE"):
            flags += ["-no-pie", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        subprocess.run([environ.get("CC", "gcc"), "-std=gnu11", "-O2", "-fno-strict-aliasing",
                        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                        f"-I{base}/sdk", f"-I{base}/engine/frame", f"-I{base}/tests",
                        f"-I{ctr}", f"-I{src}", *flags, *[src / f for f in units],
                        here / "test_native.c", "-lm", "-o", exe], check=True)
    with subprocess.Popen([tmp / "reference"], stdout=subprocess.PIPE) as ref:
        result = subprocess.run([tmp / "native"], stdin=ref.stdout)
        ref.stdout.close()
        result.check_returncode()
        assert ref.wait() == 0
