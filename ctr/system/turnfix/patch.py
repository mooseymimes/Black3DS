"""Keep both sides' choice steps when many battles have been fought.

Eidos wraps the step that asks a battle client for its action and finds the
wrapped step again by the client's address. The eight entries were never
released, so once eight different addresses had been seen every new client
was put in entry 0. In such a battle the opponent replaced the player there,
the player's step was not found and an empty choice was sent: only the
opponent moved, in every such battle until the program was restarted.

Reuse the entry that was wrapped longest ago instead. A battle has at most
four clients and each is wrapped again whenever it is asked for an action.
"""
from pathlib import Path
import sys


def patch(root):
    path = root / "stubs/ov/patch_ov093_btl_client_auto.c"
    s = path.read_text(encoding="utf-8")
    if "g_wrap_count" in s:
        return

    def edit(old, new):
        nonlocal s
        if s.count(old) != 1:
            raise RuntimeError(f"Unexpected Eidos battle client wrapper near {old!r}")
        s = s.replace(old, new)

    edit("    BtlClientStepFn fn;\n} Wrapped;\n\nstatic Wrapped g_wrapped[8];\n",
         "    BtlClientStepFn fn;\n    u32 used;           /* g_wrap_count when it was last wrapped */\n"
         "} Wrapped;\n\nstatic Wrapped g_wrapped[8];\nstatic u32 g_wrap_count;\n")
    edit("    if (slot == 8) {\n        slot = 0;\n    }\n    g_wrapped[slot].client = client;\n",
         "    if (slot == 8) {\n"
         "        /* All taken, by clients of earlier battles too: the oldest goes. */\n"
         "        for (slot = 0, i = 1; i < 8; i++) {\n"
         "            if (g_wrap_count - g_wrapped[i].used > g_wrap_count - g_wrapped[slot].used) {\n"
         "                slot = i;\n"
         "            }\n"
         "        }\n"
         "    }\n"
         "    g_wrapped[slot].used = ++g_wrap_count;\n"
         "    g_wrapped[slot].client = client;\n")
    path.write_text(s, encoding="utf-8")


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
