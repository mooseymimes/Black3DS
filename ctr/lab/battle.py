"""Attach the Lab at the two native action selectors, after the AI hooks."""
from pathlib import Path
import sys

CMAKE = r"""
set(lab_client "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov093/btl_client.c")
add_custom_command(OUTPUT "${lab_client}" APPEND
    COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/lab/battle.py" "${lab_client}"
    DEPENDS "${CTR_ROOT}/lab/battle.py")
target_sources(eidos_boot PRIVATE "${CTR_ROOT}/lab/battle.c")
set_property(SOURCE "${CTR_ROOT}/lab/battle.c" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${ALETHEIA_ROOT}/src/game" "${CMAKE_BINARY_DIR}/ovl/boot/include")
set_property(SOURCE "${CTR_ROOT}/lab/battle.c" APPEND PROPERTY COMPILE_OPTIONS
    -Werror=implicit-function-declaration -Werror=incompatible-pointer-types)
set_property(SOURCE "${CTR_ROOT}/difficulty/bridge.c" APPEND PROPERTY COMPILE_DEFINITIONS CTR_LAB=1)
"""


def hook(path):
    text = path.read_text()
    if "extern int lab_action(" in text:
        return

    def edit(anchor, replacement):
        nonlocal text
        if text.count(anchor) != 1:
            raise ValueError(f"Missing or ambiguous Lab hook in {path}: {anchor}")
        text = text.replace(anchor, replacement)

    # The intro and command menu run outside the server effect stream.
    # Never wait on a player's input or in the middle of an animation.
    anchor = "int BTL_CLIENT_StepOpenBattleWindow(BtlClient *client, int *state)\n{"
    edit(anchor, "extern int lab_scene_ready(unsigned);\n" + anchor + """
    if (!*state && !lab_scene_ready(0x80)) return 0;""")
    anchor = "            BTLV_CORE_StartMonSwap(client->view, BTL_MAIN_GetClientTrainerIndex(client->main, side, position), side, position);"
    edit(anchor, "            if (!lab_scene_ready(0x82)) return 0;\n" + anchor)
    anchor = "int BTL_CLIENT_StepSelectAction(BtlClient *client, u32 *state)\n{"
    edit(anchor, """extern int lab_action(BtlClient *);
extern int lab_receive(BtlClient *, int);
extern int lab_ai_active(void);
""" + anchor)
    # Keep forced moves and fainted slots ahead of all trainer choices.
    anchor = "        if (BTL_CLIENT_FindSupportItem(client, &client->receivedCode) == 1) {"
    edit(anchor, """        if (lab_ai_active()) {
            int decision = lab_action(client);
            if (decision == 0) return 0;
            if (decision > 0) {
                BTL_CLIENT_SetSubFn(client, (void *)(BTL_CLIENT_StepAdvanceSlot));
                break;
            }
        }
""" + anchor)
    # Facility rules allow a normal confirmed forfeit, but no bag items.
    anchor = "else if (client->isComm == 1 && !BTL_MAIN_IsRecordEnabledInComm((client->main))) {"
    edit(anchor, "else if (lab_ai_active() || (client->isComm == 1 && !BTL_MAIN_IsRecordEnabledInComm((client->main)))) {")
    anchor = "        moveOrItem = BTL_CLIENT_TakeTrainerItemToUse(client,(client->activeMon),client->sideData);"
    edit(anchor, """        if (lab_ai_active()) {
            int decision = lab_action(client);
            if (decision == 0) return 0;
            if (decision > 0) goto complete;
        }
""" + anchor)
    # Wait at the remote client's dispatch entry. The local client only
    # commits after the player has finished every slot, including Back.
    for name, replace in (("StepAutoChooseActions(BtlClient *client, u32 *state)", 0),
                          ("ChooseReplacementsAuto(BtlClient *client)", 1)):
        anchor = f"int BTL_CLIENT_{name}\n{{"
        edit(anchor, anchor + """
    if (lab_ai_active()) {
        int result = lab_receive(client, %d);
        if (result >= 0) return result;
    }""" % replace)
    anchor = "u32 BTL_CLIENT_StepStartActionSelection(BtlClient *client, s32 *state)\n{"
    edit(anchor, """extern int lab_commit(BtlClient *, int);
""" + anchor + """
    if (!*state && !lab_scene_ready(0x81)) return 0;
    if (*state == 2) return lab_commit(client, 0);""")
    anchor = """        if (BTL_CLIENT_RunSubFn(client) != 0) {
            return 1;
        }"""
    edit(anchor, """        if (BTL_CLIENT_RunSubFn(client) != 0) {
            *state = 2;
            return lab_commit(client, 0);
        }""")
    anchor = """    case 6:
        return 1;
    }
    return 0;
}

/*
 * extent: compiled 42 bytes"""
    edit(anchor, anchor.replace("return 1;", "return lab_commit(client, 1);"))
    path.write_text(text)


if __name__ == "__main__":
    target = Path(sys.argv[1])
    if target.is_dir():
        boot = target / "demo/eidos_boot.c"
        text = boot.read_text()
        anchor = "        bw_input_restart();"
        if "extern void lab_battle_reset(void);" not in text:
            if text.count(anchor) != 1:
                raise ValueError("Missing or ambiguous game restart hook")
            boot.write_text(text.replace(anchor,
                "        { extern void lab_battle_reset(void); lab_battle_reset(); }\n" + anchor))
        cmake = target / "CMakeLists.txt"
        if CMAKE not in cmake.read_text():
            with cmake.open("a") as out:
                out.write(CMAKE)
    else:
        hook(target)
