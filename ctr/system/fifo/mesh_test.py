"""Host mesh equivalence and benchmark. Optional arguments: Eidos source and host build."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def compare(one, two):
    with one.open("rb") as a, two.open("rb") as b:
        while True:
            header = a.readline()
            other = b.readline()
            assert header == other, (header, other)
            if not header:
                break
            size = int(header.split()[-1])
            expected, actual = a.read(size), b.read(size)
            assert len(expected) == len(actual) == size
            if expected != actual:
                i = next(i for i in range(size) if expected[i] != actual[i])
                i &= ~3
                raise AssertionError(
                    f"{header.decode().strip()} at byte {i}, expected {expected[i:i+16].hex()} "
                    f"got {actual[i:i+16].hex()}")


here = Path(__file__).resolve().parent
base = Path.home() / "black3ds-work"
root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else base / "base"
host = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else base / "test-wide/build"
with TemporaryDirectory() as temp:
    work = Path(temp)
    src = work / "engine/g3d"
    src.mkdir(parents=True)
    # Keep the 3DS perspective byte in the vertex layout. Only take gx.c
    # and g3d.h from the wide patch. The host test needs no presentation.
    for name in ("gx.c", "g3d.h", "hw3d.c", "raster.c"):
        shutil.copyfile(root / "engine/g3d" / name, src / name)
    (work / "engine/g2d").mkdir()
    shutil.copyfile(root / "engine/g2d/hwcompose.c", work / "engine/g2d/hwcompose.c")
    subprocess.run([sys.executable, here.parents[1] / "wide/patch.py", work], check=True)
    for name in ("hw3d.c", "hw3d.h", "raster.c", "texture.c"):
        shutil.copyfile(root / "engine/g3d" / name, src / name)
    # For NORMAL draws compare against the original FIFO, GX and lighting
    # implementations. Retain only the perspective byte in the vertex ABI.
    pristine = work / "original"
    shutil.copytree(src, pristine)
    for patch in (here.parent / "geometry.py", here / "patch.py", here.parent / "gxfast/patch.py"):
        subprocess.run([sys.executable, patch, work], check=True)
    for name, defines in (("upstream", ["-DCTR_MESH_REFERENCE"]),
                          ("reference", ["-DCTR_MESH_REFERENCE"]), ("cache", [])):
        out = work / name
        out.mkdir()
        code = pristine if name == "upstream" else src
        includes = [code, here.parents[1], root / "sdk", *(root / "engine" / n for n in ("g2d", "g3d", "frame"))]
        cmd = ["gcc", "-O3", "-m32", "-fwrapv", "-fsigned-char", "-fno-strict-aliasing",
               "-ftrivial-auto-var-init=zero", *defines, *("-I" + str(p) for p in includes),
               here / "mesh_test.c", code / "gx.c", code / "texture.c", code / "raster.c",
               host / "libeidos.a", "-Wl,--gc-sections", "-lm", "-pthread", "-ldl", "-o", out / "test"]
        subprocess.run(cmd, cwd=out, check=True)
        if name != "reference":
            lit = subprocess.check_output([out / "test", "lighting"], cwd=out, text=True,
                                          env=dict(os.environ, BW_DS_IDENTITY="0"))
            print(name, lit, flush=True)
        if name == "upstream":
            continue
        result = subprocess.check_output([out / "test"], cwd=out, text=True,
                                         env=dict(os.environ, BW_DS_IDENTITY="0"))
        print(name, result, flush=True)
    compare(work / "reference/state.bin", work / "cache/state.bin")
    compare(work / "upstream/lit.bin", work / "cache/lit.bin")
    assert int(re.search(r"(\d+) total hits", result)[1]) > 0, "Cache path was never used"
    counts = re.findall(r"(\d+) submissions [\d.]+ ms, (\d+) hits", result)
    assert len(counts) == 6 and all(n == hits for n, hits in counts), "Benchmark fell back"
    print("Byte-identical mesh output and GX state at every checkpoint.")
