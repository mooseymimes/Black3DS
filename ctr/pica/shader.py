import subprocess
import sys
from pathlib import Path

build = Path(sys.argv[1])
arrays = []
for name in ("clip", "packed"):
    binary = build / (name + ".shbin")
    subprocess.run(["picasso", "-o", binary, Path(__file__).with_name(name + ".v.pica")], check=True)
    data = ("static unsigned char " + name + "_shbin[] __attribute__((aligned(4))) = {" +
            ",".join(map(str,binary.read_bytes())) + "};\n")
    arrays.append(data)
(build / "clip.shbin.h").write_text("".join(arrays))
