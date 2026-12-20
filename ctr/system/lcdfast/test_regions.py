"""Run with EIDOS_SOURCE set to the unmodified Eidos checkout used for the port."""
from hashlib import sha256
from os import environ
from pathlib import Path
import runpy
import shutil
import subprocess
from tempfile import TemporaryDirectory

here = Path(__file__).resolve().parent
ctr = here.parents[1]
base = Path(environ["EIDOS_SOURCE"]).resolve()
original = base / "engine/g2d"
units = "bg.c hwcompose.c bg_affine.c affine.c compose.c window.c resources.c".split()


def frames(exe):
    size = 2*256*192*4 + 8
    result = []
    with subprocess.Popen([exe], stdout=subprocess.PIPE) as proc:
        while data := proc.stdout.read(size):
            assert len(data) == size
            result.append(sha256(data).digest())
        assert proc.wait() == 0 and len(result) == 360
    return result


with TemporaryDirectory() as path:
    tmp = Path(path)
    staged = tmp / "engine/g2d"
    shutil.copytree(original, staged)
    for script in [ctr / "present/fast/patch.py", ctr / "system/capture.py", here / "patch.py"]:
        runpy.run_path(str(script))["patch"](tmp)
    stub = tmp / "stubs.c"
    stub.write_text("""
void g2d_par_run(unsigned n, void(*fn)(void *,unsigned),void *arg) {
    for (unsigned i=0; i<n; ++i) fn(arg, i);
}
unsigned long long eidos_prof_begin(void) {return 0;}
void eidos_prof_end(int p, unsigned long long s) {}
""")
    for src in (original, staged):
        exe = tmp / "regions"
        flags = ["-DCHECK_MENUS"] if src == staged else []
        if environ.get("SANITIZE"):
            flags += ["-no-pie", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        subprocess.run(["gcc", "-O2", "-fno-strict-aliasing", "-ffunction-sections",
                        "-fdata-sections", "-Wl,--gc-sections", f"-I{base}/sdk",
                        f"-I{base}/engine/frame", f"-I{base}/tests", f"-I{ctr}",
                        f"-I{src}", *flags, *[src / f for f in units], stub,
                        here / "test_regions.c", "-lm", "-o", exe], check=True)
        if src == original:
            reference = frames(exe)
        else:
            for i, (before, after) in enumerate(zip(reference, frames(exe))):
                assert before == after, f"Menu image or flags differed at frame {i}"
            print("Matched 360 menu frames on both screens, including scrolling and GX changes.")
            print("Host microseconds per frame (party, scrolling summary, opaque, static summary)")
            print(*subprocess.check_output([exe, "timing"], text=True).split())
