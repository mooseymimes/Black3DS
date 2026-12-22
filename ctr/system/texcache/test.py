"""Run on Linux with gcc-multilib. EIDOS_SOURCE names an unpatched Eidos checkout."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from patch import validation

here = Path(__file__).resolve().parent
root = Path(os.environ.get("EIDOS_SOURCE", here.parents[2] / ".tools/eidos")).resolve()
with tempfile.TemporaryDirectory(dir=here) as tmp:
    tmp = Path(tmp)
    src = tmp / "engine/g3d"
    src.mkdir(parents=True)
    for name in ("gx.c", "hw3d.c", "texture.c", "raster.c"):
        shutil.copyfile(root / "engine/g3d" / name, src / name)
    for patch in (here.parent / "geometry.py", here.parent / "fifo/patch.py"):
        subprocess.run([sys.executable, patch, tmp], check=True)
    # This test deliberately uses pristine vertex structs without the
    # widescreen extension used by the separate mesh decoder tests.
    includes = ["-DCTR_MESH_REFERENCE"] + ["-I" + str(p) for p in
                (src, here.parents[1], root/"sdk", root/"engine/g2d", root/"engine/g3d", root/"engine/frame")]
    results = []
    for name in ("reference", "glide", "cached"):
        args = []
        if name == "cached":
            hw.write_text(original)
        if name != "reference":
            hw = src / "hw3d.c"
            original = hw.read_text()
            subprocess.run([sys.executable, here / "patch.py", tmp], check=True)
            complete = hw.read_text()
            # Upgrade a validation-only checkout and repeat on a full build.
            hw.write_text(validation(original))
            for _ in range(2):
                subprocess.run([sys.executable, here / "patch.py", tmp], check=True)
                assert hw.read_text() == complete
            args += ["-DCTR_TEST_CACHE", "-Wl,--wrap=malloc,--wrap=calloc"]
            if name == "glide":
                args.append("-DCTR_SUMMIT_REFERENCE")
        exe = tmp / name
        cmd = ["gcc", "-m32", "-O3", "-fwrapv", "-fsigned-char", "-fno-strict-aliasing",
               "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
               *includes, *args, here / "test.c", src / "texture.c", "-o", exe, "-lm"]
        subprocess.run(cmd, cwd=tmp, check=True)
        digest = hashlib.sha256()
        with subprocess.Popen([exe], stdout=subprocess.PIPE) as test:
            for block in iter(lambda: test.stdout.read(1 << 20), b""):
                digest.update(block)
            assert test.wait() == 0
        times = subprocess.check_output([exe, "speed"], text=True)
        results.append((digest.hexdigest(), list(map(float, times.split()))))
    assert len(set(r[0] for r in results)) == 1, results
    print("Matched hashes and pixels across 96 swaps and cache pressure tests:", results[0][0])
    for kind, before, after in zip(("PAL16", "DIRECT", "animated PAL256", "COMP"),
                                   results[1][1], results[2][1]):
        print(f"{kind}: {before:.2f} -> {after:.2f} us/swap, {before/after:.2f}x")
    if "DEVKITARM" in os.environ:
        cc = Path(os.environ["DEVKITARM"]) / "bin/arm-none-eabi-gcc"
        subprocess.run([cc, "-O3", "-fsigned-char", "-march=armv6k", "-mtune=mpcore", *includes,
                        "-c", src / "hw3d.c", "-o", tmp/"arm.o"], cwd=tmp, check=True)
        print("ARM11 object compiled")
