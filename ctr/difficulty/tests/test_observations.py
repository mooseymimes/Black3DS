"""Run with the private workspace printed by build.sh as the only argument."""
from pathlib import Path
import subprocess
import sys
import tempfile

tests = Path(__file__).resolve().parent
ai = Path(sys.argv[1]).resolve() / "eidos" / "ctr_ai"
with tempfile.TemporaryDirectory() as scratch:
    exe = Path(scratch) / "observations"
    subprocess.run(["gcc", "-std=gnu11", "-O1", "-fsanitize=address,undefined",
                    "-no-pie", "-fno-sanitize-recover=all", "-I", ai, tests / "observations.c",
                    *sorted(ai.glob("*.c")), "-o", exe], check=True)
    subprocess.run([exe], cwd=scratch, check=True)
