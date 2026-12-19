"""Add Battle Lab to Black's Continue / New Game menu after offline.py.

Row 5 has a normal frame, font and palette but was left out by the port
(the obsolete WFC settings utility). Reuse its slot without moving or
replacing any of the game's available commands. Patch after ovlink so
the native callbacks do not become emulated DS symbols.
"""
from pathlib import Path
import sys

CMAKE = r"""
set(lab_menu "${CMAKE_BINARY_DIR}/ovl/boot/src")
set(lab_units "${lab_menu}/src/game/ov088/startmenu.c" "${lab_menu}/src/game/ov093/btl_server_flow.c")
foreach(unit BuildRowList CreateRowWindows LayoutRows StateSelectRow MenuExit)
    list(APPEND lab_units "${lab_menu}/port/patch_ov088_STARTMENU_${unit}.c")
endforeach()
foreach(unit IN LISTS lab_units)
    add_custom_command(OUTPUT "${unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/lab/title.py" "${unit}"
        DEPENDS "${CTR_ROOT}/lab/title.py")
endforeach()
target_sources(eidos_boot PRIVATE "${CTR_ROOT}/lab/link.c" "${CTR_ROOT}/lab/session.c")
set_property(SOURCE "${CTR_ROOT}/present/present.c" APPEND PROPERTY COMPILE_DEFINITIONS CTR_LAB=1)
set_property(SOURCE "${CTR_ROOT}/lab/link.c" APPEND PROPERTY COMPILE_DEFINITIONS
    BW_WASM_NATIVE_LAYOUT=1 BW_WASM_PORT_SOURCE=1)
set_property(SOURCE "${CTR_ROOT}/lab/link.c" APPEND PROPERTY COMPILE_OPTIONS -fshort-enums)
"""


def patch(path):
    text = path.read_text()
    if "/* CTR Lab */" in text:
        return

    def edit(before, after):
        nonlocal text
        if text.count(before) != 1:
            raise ValueError(f"Missing or ambiguous {before!r} in {path}")
        text = text.replace(before, after)

    unit = path.stem.split("_")[-1]
    if path.name == "btl_server_flow.c":
        anchor = "if (BTL_SERVER_FLOW_ProcAfterMemberIn(flow)) result = 1;"
        edit(anchor, anchor + """
    /* Use the same timed static field slots and messages as hand_waza.
     * Native expiration and moves that cancel an existing room still apply. */
    {
        extern int lab_room_id(void);
        int room = lab_room_id();
        if (room && BTL_SERVER_FLOW_TryRegisterFieldSlot(flow, room, BTL_SICKCONT_MakeKind2Index(5), 0)) {
            if (room == 1) {
                int lead = BTL_SERVER_FLOW_GetPokeIdAtPos(flow, 0);
                BTL_SERVER_FLOW_PushMsgSet(flow, 0x359, 1, &lead);
            } else {
                BTL_SERVER_FLOW_PushMsgStd(flow, room == 6 ? 0xb2 : 0xb4, 0, 0);
            }
            result = 1;
        }
    }""")
    elif unit == "BuildRowList":
        anchor = "(p + i)[0x120] = 1;"
        edit(anchor, anchor + "\n    i++;\n    (p + i)[0x120] = 5;")
    elif unit == "CreateRowWindows":
        edit("a = MSGDATA_AllocString(p->f5c, 3);", 'a = ascii_obj("BATTLE LAB", 10);')
    elif unit == "LayoutRows":
        edit("""            STARTMENU_SetRowActorY(p, 5, y * 8 + gStartMenuRowInfo[v].f2 * 8 / 2);
            obj = *(void **)(p + 0x30);""",
             """            CLACT_SetActorDrawEnable(*(void **)(p + 0x30), 0);
            goto next;""")
    elif unit == "startmenu":
        edit("CLACT_SetActorDrawEnable(work->rowActors[5], 1);",
             "CLACT_SetActorDrawEnable(work->rowActors[5], 0);")
    elif unit == "StateSelectRow":
        anchor = "int STARTMENU_StateSelectRow(char *p)\n{"
        edit(anchor, anchor + """
    extern int lab_title_tick(int);
    int lab = lab_title_tick(0);
    if (lab == 2) {
        *(u8 *)(p + 0x129) = 5;
        return STARTMENU_BeginFadeIn(p, 1);
    }
    if (lab) return 5;""")
        edit("return STARTMENU_BeginSelectAnim(p, 9);", "lab_title_tick(1);\n            return 5;")
    elif unit == "MenuExit":
        edit("PROCSYS_ReplaceGlobal((int)ov016_id, d_021D77AC, 0);",
             "{ extern void lab_battle_launch(void); lab_battle_launch(); }")
    else:
        raise ValueError(path)
    path.write_text("/* CTR Lab */\n" + text)


if __name__ == "__main__":
    target = Path(sys.argv[1])
    if target.is_dir():
        cmake = target / "CMakeLists.txt"
        if CMAKE not in cmake.read_text():
            with cmake.open("a") as f:
                f.write(CMAKE)
    else:
        patch(target)
