"""Give the visiting trainer the native view and controls for client 1.

Both simulations keep the same canonical slot order. SetupOwnClient already
maps local-first parties through netId and establishes ownFirstSlot, which
the native camera, target picker and result calculation use.
"""
from pathlib import Path
import sys

CMAKE = r"""
foreach(unit btl_main btlv_scu)
    set(lab_view_unit "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov093/${unit}.c")
    add_custom_command(OUTPUT "${lab_view_unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/lab/perspective.py" "${lab_view_unit}"
        DEPENDS "${CTR_ROOT}/lab/perspective.py")
endforeach()
"""

PRESENTATION = r"""
foreach(unit btl_client_gimmick btlv_scu_message)
    set(lab_scene_unit "${CMAKE_BINARY_DIR}/ovl/boot/src/port/patch_ov093_${unit}.c")
    add_custom_command(OUTPUT "${lab_scene_unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/lab/perspective.py" "${lab_scene_unit}"
        DEPENDS "${CTR_ROOT}/lab/perspective.py")
endforeach()
"""


def hook(path):
    text = path.read_text()
    marker = "/* Lab native perspective */"
    if marker in text:
        return

    def edit(anchor, replacement):
        nonlocal text
        if text.count(anchor) != 1:
            raise ValueError(f"Missing or ambiguous Lab view hook in {path}: {anchor}")
        text = text.replace(anchor, replacement)

    if path.name == "patch_ov093_btl_client_gimmick.c":
        # The port replaces StepRunServerCommands. Preserve the decoded
        # command while the peer finishes its previous effect. State 5 is
        # entered once per command, even if the handler keeps seqState 0.
        edit("""        CL_SEQ_STATE(cl) = 0;
        (*state)++;
        /* falls through */
    case 3:""", """        CL_SEQ_STATE(cl) = 0;
        *state = 5;
        /* falls through */
    case 5: {
        extern int lab_scene_ready(unsigned);
        if (CL_VIEW(cl) && !lab_scene_ready(CL_SEQ_CODE(cl))) return 0;
        *state = 3;
    }
        /* falls through */
    case 3:""")
    elif path.name == "patch_ov093_btlv_scu_message.c":
        # Keep the native stream, including its callbacks and page breaks.
        # PRINTSYS_SplitWait interprets -6 as six glyphs per update.
        anchor = "    struct TextPrinter *stream;"
        edit(anchor, anchor + """
    extern int lab_fast_active(void);
    int fast = lab_fast_active();""")
        anchor = "BTL_MAIN_GetTextSpeedFrames((struct BtlMain *)scu->context)"
        edit(anchor, "fast ? -6 : " + anchor)
        # Cap the resolved waits. 0xff uses the default between pages but
        # zero at the end so the yes/no prompt can take input right away.
        anchor = "    scu->msgWaitReload = scu->msgWait;"
        edit(anchor, """    if (fast) {
        if (scu->msgWait > 20) scu->msgWait = 20;
        if (scu->msgWaitEnd > 20) scu->msgWaitEnd = 20;
    }
""" + anchor)
        # In a link battle Black advances messages automatically. A local
        # tap should never fast-forward the animation on only one console.
        # In solo Fast, A still advances a page but holding it must not
        # override the printer with the slower speed from the save.
        anchor = "static int scu_update_message(BtlvScu *scu)\n{"
        edit(anchor, anchor + """
    extern int lab_is_local(void);
    extern int lab_fast_active(void);""")
        cond = "BTL_MAIN_GetCommPos((struct BtlMain *)scu->context) == 0"
        edit(f"if ({cond}) {{", f"if (!lab_is_local() && !lab_fast_active() && {cond}) {{")
        edit(f"if ({cond})\n", f"if (!lab_is_local() && {cond})\n")
    elif path.name == "btl_main.c":
        # Same in-memory defaults as BTL_MAIN_SeqSyncRules. Despite the
        # field name, the engine uses 1 to play the battle animations.
        anchor = "      main->flags.noBattleAnim = (u8) flagBit;"
        edit(anchor, anchor + """
      { extern int lab_is_local(void);
        if (lab_is_local()) {
            main->textSpeed = 2;
            main->flags.noBattleAnim = 1;
        }
      }""")
        anchor = "      BTL_CALC_Init(&main->rng, main->heapId);"
        edit(anchor, """      { extern void lab_battle_seed(BtlRngState *); lab_battle_seed(&main->rng); }
""" + anchor)
        anchor = "void BTL_MAIN_SetupOwnClient(struct BtlMain *main, struct BattleSetupParam *setup)\n{"
        edit(anchor, "extern int lab_is_guest(void);\nextern int lab_is_local(void);\n" + anchor)
        # Chatot's Chatter effectiveness depends on the save's recorded
        # voice. On both devices leave the cleared voice pointers alone.
        anchor = "    BTL_MAIN_InitClientParties(main, setup);"
        edit(anchor, anchor + "\n    if (lab_is_local()) return;")
        anchor = "void BTL_MAIN_InitFirstTwoTrainerSlots(struct BtlMain *main, struct BattleSetupParam *setup)\n{"
        edit(anchor, anchor + """
    if (lab_is_guest()) {
        BTL_TRAINER_SLOT_InitPlayer(&main->trainers[1], main->heapId, main->playerStatus);
        BTL_TRAINER_SLOT_InitFromData(&main->trainers[0], setup->trainerData[1]);
        return;
    }""")
        edit("    if (setup->ownsSlots)\n        client = main->clients[setup->netId];",
             "    if (setup->ownsSlots || lab_is_guest())\n        client = main->clients[setup->netId];")
        # Change only clientKind. Keep clientId, adapter order, slot count
        # and the two server-side action streams identical on both systems.
        for mode, count in (("Single", 1), ("Double", 2)):
            start = text.index(f"int BTL_MAIN_TaskSetup{mode}(u32 *unused, void *arg)\n{{")
            body = text[start:text.index("\n}", start)]
            new = body
            for client in (0, 1):
                anchor = f"setup->netHandle, {client}, {count}, {client}, isComm,"
                if new.count(anchor) != 1:
                    raise ValueError(f"Missing client {client} for {mode} in {path}")
                kind = "!lab_is_guest()" if client else "lab_is_guest()"
                new = new.replace(anchor, f"setup->netHandle, {client}, {count}, {kind}, isComm,")
            edit(body, new)
    elif path.name == "btlv_scu.c":
        # Three double steps reach the same alpha as six normal steps.
        # Only the text box fades change, not the move or sprite tasks.
        for state in (1, 4):
            anchor = f"        fade->stepsLeft = 6;\n        fade->state = {state};"
            edit(anchor, anchor + """
        { extern int lab_fast_active(void);
          if (lab_fast_active()) {
              fade->stepsLeft /= 2;
              fade->evADelta *= 2;
              fade->evBDelta *= 2;
          }
        }""")
        # The single trainer opening gets the correct trainer from the
        # flipped camera but hardcodes client 1 for its second line.
        anchor = "BTL_MSG_FormatArgs(scu->textBuf, 14, 2, 1, intro->single.monId);"
        edit(anchor, """{ extern int lab_is_guest(void);
              BTL_MSG_FormatArgs(scu->textBuf, 14, 2,
                  lab_is_guest() ? intro->single.trainerIdx : 1, intro->single.monId); }""")
    else:
        raise ValueError(path)
    path.write_text(marker + "\n" + text)


if __name__ == "__main__":
    target = Path(sys.argv[1])
    if target.is_dir():
        cmake = target / "CMakeLists.txt"
        for fragment in (CMAKE, PRESENTATION):
            if fragment not in cmake.read_text():
                with cmake.open("a") as out:
                    out.write(fragment)
    else:
        hook(target)
