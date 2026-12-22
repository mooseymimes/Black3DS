"""Load the nature table at start-up.

Eidos copies the 25 by 5 table of nature effects out of the player's own ARM9
file with bw_load_nature_table(), but only its tests call that. In the game the
table stayed at zero, so every nature was neutral: no stat was raised or
lowered, for the player and for opponents alike.
"""
from pathlib import Path
import sys


def patch(root):
    path = root / "sdk/game_globals.c"
    s = path.read_text(encoding="utf-8")
    call = "    if (bw_load_nature_table() != 0) {\n"
    if call in s:
        return
    anchor = "    BW_REG(BW_NATURE_TABLE_ADDRESS, func_02019B04_Table,\n"
    if s.count(anchor) != 1:
        raise RuntimeError("Unexpected Eidos nature table registration")
    s = s.replace(anchor, call + '        printf("nature table: ARM9 data missing\\n");\n    }\n' + anchor)
    if "#include <stdio.h>" not in s:
        s = s.replace("#include <string.h>\n", "#include <stdio.h>\n#include <string.h>\n", 1)
    path.write_text(s, encoding="utf-8")


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
