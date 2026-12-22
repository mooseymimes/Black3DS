"""The nature table is loaded once, before the game can reach it."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
root = Path(os.environ.get("EIDOS_SOURCE", here.parents[2] / ".tools/eidos")).resolve()
with tempfile.TemporaryDirectory() as tmp:
    target = Path(tmp) / "sdk/game_globals.c"
    target.parent.mkdir()
    shutil.copyfile(root / "sdk/game_globals.c", target)
    before = target.read_text(encoding="utf-8")
    subprocess.run([sys.executable, "-B", here / "patch.py", tmp], check=True)
    after = target.read_text(encoding="utf-8")
    subprocess.run([sys.executable, "-B", here / "patch.py", tmp], check=True)
    assert target.read_text(encoding="utf-8") == after
    call, table = "if (bw_load_nature_table() != 0) {", "BW_REG(BW_NATURE_TABLE_ADDRESS, func_02019B04_Table,"
    assert before.count(call) == 0 and after.count(call) == 1 and after.count(table) == 1
    body = after.index("bw_game_globals_register(")
    assert after.index("int bw_load_nature_table(void)") < body < after.index(call) < after.index(table)
print("nature table: loaded in registration, patch repeats safely")
