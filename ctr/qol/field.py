"""Attach optional movement and text settings to generated game units only."""
from pathlib import Path
import sys


CMAKE = r"""
foreach(qol_unit IN ITEMS
        "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov021/field_player_grid.c"
        "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov021/field_player.c"
        "${CMAKE_BINARY_DIR}/dsaddr/game/arm9/printsys.c")
    add_custom_command(OUTPUT "${qol_unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/qol/field.py" "${qol_unit}"
        DEPENDS "${CTR_ROOT}/qol/field.py")
endforeach()
"""

MARKER = "/* CTR field QoL */\n"


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Expected exactly one field hook at {old!r}")
    return text.replace(old, new)


def movement(name, source):
    if name == "field_player_grid.c":
        # Only the on-foot walk/run decision, after the forced move test.
        gate = "(request->dashAllowed & 1) && "
        source = once(source, gate + "(request->keyHeld & 2)",
                      gate + "(!!(request->keyHeld & 2) != !!ctr_qol_auto_run())")
    elif name == "field_player.c":
        # Non-grid maps use a separate movement controller. Pass it a local
        # held-key mask. Do not synthesize an input event or affect menus.
        call = "    FIELD_PLAYER_NOGRID_Update(player->nogrid, a, b);"
        source = once(source, call, """    if ((b & 0xf0u) && ctr_qol_auto_run() && FIELD_PLAYER_CheckMoveRestrictFlag(player))
        b ^= 2u;
""" + call)
    else:
        raise ValueError(f"Unexpected field source {name}")
    return "extern int ctr_qol_auto_run(void);\n" + source


def printer(source):
    # Let the native stream own pauses, scrolling, input and callbacks.
    # Batch ordinary glyphs, with a finite budget even for a malformed stream.
    anchor = "            glyphIndex = 0;"
    source = once(source, anchor, """            const int ctr_instant = ctr_qol_instant_text() &&
                printer->waitFrames == printer->defaultWait &&
                printer->glyphsPerTick == printer->defaultGlyphs;
            int ctr_dirty = 0;
            if (ctr_instant)
                glyphsThisTick = 256;
""" + anchor)
    source = once(source, "} else if (code != 0xFFFE) {",
                  "} else if (!ctr_instant && code != 0xFFFE) {")

    # A window upload per character would be expensive on Old 3DS. Flush
    # pending glyphs before any command that could clear the window.
    transfer = "BMP_WIN_TransferChars(printer->bmpWin);"
    source = once(source, "                        " + transfer,
                  """                        if (ctr_instant)
                            ctr_dirty = 1;
                        else
                            """ + transfer)
    command = "                            PRINTSYS_Apply(printer);"
    source = once(source, command, """                            if (ctr_dirty) {
                                """ + transfer + """
                                ctr_dirty = 0;
                            }
                            if (ctr_instant)
                                glyphIndex = glyphsThisTick;
""" + command)
    step = "                    glyphIndex++;"
    source = once(source, step, """                    if (ctr_instant && (printer->state || printer->callbackResult ||
                                        printer->flags.bits.halted || printer->waitCounter))
                        break;
""" + step)
    end = "                } while (glyphIndex < glyphsThisTick);"
    source = once(source, end, end + """
                if (ctr_dirty)
                    """ + transfer)
    return "extern int ctr_qol_instant_text(void);\n" + source


def patch(path):
    if path.is_dir():
        cmake = path / "CMakeLists.txt"
        if CMAKE not in cmake.read_text():
            with cmake.open("a") as file:
                file.write(CMAKE)
        return
    source = path.read_text()
    if source.startswith(MARKER):
        return
    updated = printer(source) if path.name == "printsys.c" else movement(path.name, source)
    path.write_text(MARKER + updated)


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
