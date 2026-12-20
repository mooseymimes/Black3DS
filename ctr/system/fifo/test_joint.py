"""Test the projected mesh path with the same Eidos source used by build.sh."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
ctr = here.parents[1]
root = Path(sys.argv[1] if len(sys.argv) > 1 else
            os.environ.get("EIDOS_SOURCE", ctr.parent.parent / "eidos")).resolve()
with tempfile.TemporaryDirectory() as folder:
    work = Path(folder)
    for name in ("g3d/g3d.h", "g3d/gx.c", "g3d/mtx.c", "g3d/hw3d.c",
                 "g3d/raster.c", "g2d/hwcompose.c"):
        dest = work / "engine" / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / "engine" / name, dest)
    subprocess.run([sys.executable, "-B", ctr / "wide/patch.py", work], check=True)
    src = work / "engine/g3d"
    exe = work / "joint"
    subprocess.run(["gcc", "-std=gnu11", "-O1", "-fwrapv", "-ffunction-sections",
                    "-fno-strict-aliasing", "-Wl,--gc-sections", "-no-pie",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    f"-I{src}", f"-I{ctr}", f"-I{root}/sdk", f"-I{root}/engine/g2d",
                    here / "test_joint.c", src / "mtx.c", root / "engine/g3d/light.c",
                    "-lm", "-o", exe], check=True)
    subprocess.run([exe], cwd=work, check=True)
