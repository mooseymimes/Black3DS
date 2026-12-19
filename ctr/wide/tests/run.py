"""Build the synthetic display tests without writing into the checkout."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

wide = Path(__file__).resolve().parents[1]
base = Path(os.environ["EIDOS_SOURCE"]).resolve()
frame = base / "engine/frame"
gx = base / "engine/g3d"
bg = base / "engine/g2d"
sdk = base / "sdk"

with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    g3d = work / "engine/g3d"
    g2d = work / "engine/g2d"
    for folder in (g3d, g2d):
        folder.mkdir(parents=True)
    for name in ("g3d.h", "gx.c", "hw3d.c", "hw3d.h", "raster.c"):
        shutil.copyfile(gx / name, g3d / name)
    shutil.copyfile(bg / "hwcompose.c", g2d / "hwcompose.c")
    subprocess.run([sys.executable, "-B", wide / "patch.py", work], check=True)

    common = [wide / "wide.c", frame / "prof.c"]
    common += [bg / f"{name}.c" for name in ("affine", "bg_affine", "bg", "window", "par", "compose", "resources")]
    common += [sdk / f"{name}.c" for name in ("plat_thread", "host_vm", "dsmem", "panic", "plat_crash")]
    engine = [*g3d.glob("*.c"), g2d / "hwcompose.c", gx / "mtx.c", gx / "light.c", gx / "texture.c"]
    for test, sources in (("smoke", common + engine), ("bgfx", common), ("weather", [])):
        exe = work / test
        subprocess.run(["gcc", "-std=gnu11", "-O2", "-fsigned-char", "-ffunction-sections",
                        "-fdata-sections", "-Wl,--gc-sections", f"-I{wide}", f"-I{g3d}",
                        f"-I{sdk}", f"-I{bg}", f"-I{frame}", wide / "tests" / f"{test}.c",
                        *sources, "-lm", "-lpthread", "-o", exe], cwd=work, check=True)
        subprocess.run([exe], cwd=work, check=True)
