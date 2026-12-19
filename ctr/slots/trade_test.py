"""Linux / WSL paired tests for the portable save trade protocol."""
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent

def compile_peers(root, cc):
    host, guest = root / "host.o", root / "guest.o"
    subprocess.run([*cc, "-c", here / "trade.c", "-o", host], check=True)
    names = subprocess.check_output(["nm", "-g", "--defined-only", host], text=True)
    rename = [f"-D{name}=guest_{name}" for line in names.splitlines()
              if (name := line.split()[-1]).startswith("trade_")]
    subprocess.run([*cc, *rename, "-c", here / "trade.c", "-o", guest], check=True)
    return [host, guest]

if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        cc = ["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g",
              "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
        peers = compile_peers(root, cc)
        subprocess.run([*cc, here / "trade_test.c", *peers, "-o", root / "test"], check=True)
        subprocess.run([root / "test"], check=True, timeout=20)
        subprocess.run([*cc, "-pthread", "-DLAB_TRADE_TEST", here.parent / "lab/link_test.c",
                        here / "radio_test.c", peers[0], "-o", root / "radio"], check=True)
        subprocess.run([root / "radio"], check=True, timeout=50)
