"""Compare deferred field geometry, staged actors and sorted effects using synthetic scenes."""
from os import environ
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

here = Path(__file__).resolve().parent
base = Path(environ.get("EIDOS_SOURCE", here.parents[1] / ".tools/eidos")).resolve()
engine = base / "engine/g3d"
with TemporaryDirectory() as tmp:
    root = Path(tmp)
    header = (engine / "g3d.h").read_text()
    marker = "    u8   r, g, b;\n} G3dVertex;"
    assert header.count(marker) == 1
    (root / "g3d.h").write_text(header.replace(marker, marker.replace("b;", "b, ctr_perspective;")))
    source = (here / "render.inc").read_text()
    end = source.index("} PicaBatch;") + len("} PicaBatch;")
    (root / "batch_type.h").write_text(source[source.rindex("typedef struct {", 0, end):end])
    for test in ("battle_stage", "deferred"):
        exe = root / test
        subprocess.run([environ.get("CC", "gcc"), "-O2", "-std=gnu11", "-DCTR_BENCHMARK",
                        "-fno-strict-aliasing", "-no-pie", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all", f"-I{root}", f"-I{here.parent}", f"-I{base}/sdk",
                        f"-I{engine}", f"-I{base}/engine/g2d", here / f"test_{test}.c",
                        "-o", exe], check=True)
        subprocess.run([exe], check=True)
