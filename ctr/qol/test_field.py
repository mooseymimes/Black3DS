"""Run with ALETHEIA_SOURCE set as for build.sh. No game files are modified."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from field import patch


def definition(source, name):
    pattern = rf"^[\w *]+\b{name}\([^;{{]*\)\s*\{{.*?^\}}"
    matches = re.findall(pattern, source, re.MULTILINE | re.DOTALL)
    if len(matches) != 1:
        raise ValueError(f"Expected exactly one definition of {name}")
    return matches[0]


def prepare(scratch, game):
    def generate(name):
        dest = scratch / Path(name).name
        dest.write_text((game / name).read_text())
        patch(dest)
        result = dest.read_text()
        patch(dest)
        assert result == dest.read_text()
        return result

    grid = generate("ov021/field_player_grid.c")
    player = generate("ov021/field_player.c")
    printer = generate("arm9/printsys.c")
    parts = [definition(grid, "FIELD_PLAYER_GRID_StartWalkOnFoot"),
             definition(player, "FIELD_PLAYER_UpdateNogrid")]
    for typ in ("union TextPrinterFlags", "struct TextPrinter"):
        parts.append(re.search(rf"^{typ} \{{.*?^\}};", printer, re.M | re.S)[0])
    for name in ("TagGroupOrNone", "TagKindByte", "TagKindOrNone", "TagParam",
                 "TagParamOfCursor", "SkipTag", "SetWaitState", "PRINTSYS_SplitWait",
                 "PRINTSYS_PrintStreamResetSpeed", "PRINTSYS_PrintStep",
                 "PRINTSYS_Apply", "PRINTSYS_Task"):
        parts.append(definition(printer, name))
    (scratch / "generated.inc").write_text("\n".join(parts))


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    root = Path(os.environ.get("ALETHEIA_SOURCE", here.parents[2] / "aletheia-main"))
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        prepare(folder, root / "src/game")
        exe = folder / "test"
        subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-O1", "-Wall", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                        "-I", folder, here / "field_test.c", "-o", exe], check=True)
        subprocess.run([exe], check=True)
