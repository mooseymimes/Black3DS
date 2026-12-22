"""Compile the editor's rules on the host; check the patcher when a build tree is given."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

import summary

HERE = Path(__file__).resolve().parent


def rules():
    with tempfile.TemporaryDirectory() as work:
        out = Path(work) / "summary_test"
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", str(HERE / "summary_test.c"), "-o", str(out)], check=True)
        subprocess.run([str(out)], check=True)


def patcher(folder):
    """Each generated unit takes its hooks once, and only once."""
    with tempfile.TemporaryDirectory() as work:
        for name in summary.UNITS:
            text = (folder / name).read_text()
            text = text[len(summary.MARKER):] if text.startswith(summary.MARKER) else text
            if "ctr_sum_" in text:
                raise SystemExit(f"{name} is already patched; use an unpatched tree")
            unit = Path(work) / name
            unit.write_text(text)
            summary.patch(unit)
            once = unit.read_text()
            summary.patch(unit)
            assert once == unit.read_text() and once.startswith(summary.MARKER)
    print("summary hooks: ok")


if __name__ == "__main__":
    rules()
    if len(sys.argv) > 1:
        patcher(Path(sys.argv[1]))
