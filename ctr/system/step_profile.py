"""Stage frame timing, battle camera depth and the field menu idle signal."""
from pathlib import Path
import sys


def once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"Unexpected step profiling anchor {old!r}")
    return source.replace(old, new)


HEADER = '#include "system/step_profile.h"\n'


def translated(source, filename):
    """Run after dsaddr so no instrumentation enters the original game tree."""
    if HEADER in source:
        return source

    def scope(part, first, last=None):
        nonlocal source
        begin = source.index("\n    " + first) + 1
        end = source.index("\n", source.index(last or first, begin))
        indent = " " * (len(first) - len(first.lstrip()) + 4)
        tag = "ctr_from_" + part.lower()
        source = (source[:begin] + indent + f"CTR_STEP_BEGIN({tag}, CTR_STEP_{part}, 0);\n" +
                  source[begin:end] + "\n" + indent + f"CTR_STEP_END({tag});" + source[end:])

    if filename == "gfl_use.c":
        scope("IRQ", "GFL_USE_CallVBlankHook();")
        scope("VRAM", "GFL_USE_DoVramTransfer();")
        scope("TASKS", "TCB_Main((struct TcbSystem *)(_GflUse.runtime->mainTasks));")
        scope("BG", "BG_SYS_Update();", "FADE_Update();")
        scope("SYSTEMS", "    GFL_USE_PollPowerExit();", "GFL_USE_NoOpFrameHook();")
        scope("PROCESS", "PROCSYS_MainGlobal();")
        scope("SOUND", "GFL_USE_UpdateSound();")
    elif filename == "btlv_effect.c":
        scope("SCRIPT", "    gBtlvEff->effvmActive = BTLV_EFFVM_Main(gBtlvEff->effvm);",
              "TCB_Main(gBtlvEff->owner);")
        scope("ANIM", "    BTLV_MCSS_Update(gBtlvEff->mcss);", "BTLV_CLACT_Draw(gBtlvEff->clact);")
        scope("STAGE", "    G3D_SYSTEM_DrawStart();", "BTLV_FIELD_Draw(gBtlvEff->field);")
        scope("CELLS", "    BTLV_MCSS_Draw(gBtlvEff->mcss);")
        scope("PARTICLES", "    PARTICLE_Main();", "G3D_SYSTEM_DrawEnd();")
    elif filename == "mcss.c":
        from cells.patch import batch_cells
        source = batch_cells(source)
        # Capture clip W before the battle renderer divides the coordinates
        # and submits the same animated cell grid as a flat overlay.
        start = "void MCSS_Draw(McssSys *sys)\n{"
        source = once(source, start, start + """
    extern void ctr_battler_reset(void);
    extern void ctr_battler_note(unsigned, unsigned, int);
    ctr_battler_reset();""")
        project = "            MCSS_MulVecMtx44(&pos, &viewMtx, &pos, &projW);"
        source = once(source, project, project + """
            ctr_battler_note(work->texImage.vramAddr[0],
                work->plttProxy.vramAddr[0] >> (4 - (work->plttProxy.fmt == 2)), projW);""")
    elif filename == "field_menu.c":
        # Sample after input and transitions. Never keep a pointer to the
        # menu, which belongs to the game's unloadable field overlay.
        delete = "void FIELD_MENU_Delete(FieldMenu *menu)\n{\n    u8 i;"
        source = once(source, delete, "extern void ctr_field_menu(int);\n\n" +
                      delete + "\n\n    ctr_field_menu(0);")
        done = "    return PRINTSYS_QUE_Main(menu->printQue);"
        source = once(source, done,
                      "    ctr_field_menu(menu->state == FIELD_MENU_STATE_IDLE);\n" + done)
    elif filename == "fieldmap.c":
        scope("FIELD", "UI_ResetFrameCounter();", "CLACT_DrawSystem();")
        scope("CONTROL", "    fieldMap->ctrlFuncs->main(fieldMap, &fieldMap->nowPos);",
              "FIELD_CLOCK_Update(fieldMap->gameData);")
        scope("SUBSCREEN", "FIELD_SUBSCREEN_Main(fieldMap->subscreen);")
        scope("MOTION", "    FLDMMDL_UpdateSysProc(fieldMap->mmdlSys);")
        scope("FIELD_TASKS", "FIELD_GIMMICK_RunMapCallback(fieldMap);",
              "FIELD_TASK_MANAGER_Update(fieldMap->taskManager);")
        scope("MAP_UPDATE", "FIELD_G3D_MAPPER_SetFocusPos(fieldMap->g3dMapper, &fieldMap->nowPos);",
              "FIELDMAP_UpdateG3d(fieldMap);")
        scope("BLOCKS", "FIELD_G3D_MAPPER_StepBlocks(fieldMap->g3dMapper);")
        for p in (0, 1):
            draw = f"FIELD_G3D_MAPPER_Draw(fieldMap->g3dMapper, fieldMap->g3dCamera, {p});"
            scope("MAP", draw)
            source = once(source, draw, "{ extern unsigned ctr_vista_in_map; "
                          "++ctr_vista_in_map; " + draw + " --ctr_vista_in_map; }")
        scope("ACTORS", "FIELD_EFFECT_Draw(fieldMap->effect);",
              "BILLBOARD_ACT_Draw(fieldMap->groundBbdAct, fieldMap->g3dCamera, fieldMap->g3dLight);")
        scope("FX", "BILLBOARD_ACT_Draw(fieldMap->effectBbdAct, fieldMap->g3dCamera, fieldMap->g3dLight);",
              "FLD3D_CI_DrawEffect(fieldMap->fld3dCi);")
    else:
        raise ValueError(filename)
    return HEADER + source


def boot(source):
    if HEADER in source:
        return source
    signature = "static void boot_frame(void *user)\n{"
    source = once(source, signature, signature + "\n    if (ctr_collect) ctr_step_halt();")
    tail = "    g_game_since = eidos_prof_begin();"
    source = once(source, tail, "    if (ctr_collect) ctr_step_resume();\n" + tail)
    poll = "        if (!ctr_present_poll(&pad)) {"
    source = once(source, poll, "        const unsigned long long ctr_poll_start = CTR_START();\n" + poll)
    button = "        state.buttons = pad.buttons;"
    source = once(source, button, "        if (ctr_poll_start) ctr_step_poll(ctr_poll_start);\n" + button)
    return HEADER + '#include "telemetry.h"\n' + source


def geometry(source):
    if HEADER in source:
        return source
    start = "        const int outer = g_hw.in_list;"
    stop = "        eidos_prof_end(EIDOS_PROF_GEOM, t0);"
    source = once(source, start, start + "\n        CTR_STEP_BEGIN(ctr_from_fifo, CTR_STEP_FIFO, bytes);")
    return HEADER + once(source, stop, "        CTR_STEP_END(ctr_from_fifo);\n" + stop)


def configure(source, name, target, unit):
    # Only these custom commands change. Preserve all other generation
    # dependencies, including overlay-specific declarations and cut lists.
    script = "${CTR_ROOT}/system/step_profile.py"
    anchor = "        set_source_files_properties(${" + target + "} PROPERTIES"
    match = f'{name} STREQUAL "src/game/{unit}"'
    if unit == "arm9/gfl_use.c":
        match += f' OR {name} STREQUAL "src/game/arm9/mcss.c"'
    elif unit == "ov021/fieldmap.c":
        previous = f"        if({match})"
        match += f' OR {name} STREQUAL "src/game/ov021/field_menu.c"'
        existing = f"        if({match})"
        match += f' OR {name} STREQUAL "src/game/ov094/btlv_effect.c"'
        if script in source and f"        if({match})" not in source:
            return once(source, existing if existing in source else previous, f"        if({match})")
    if script in source:
        return source
    extra = f'''        if({match})
            add_custom_command(OUTPUT ${{{target}}} APPEND
                COMMAND ${{Python3_EXECUTABLE}} {script} --generated ${{{target}}}
                DEPENDS {script} ${{CTR_ROOT}}/system/cells/patch.py)
        endif()
'''
    return once(source, anchor, extra + anchor)


def update(path, transform, *args):
    source = path.read_text()
    updated = transform(source, *args)
    if updated != source:
        path.write_text(updated)


def patch(root):
    update(root / "demo/eidos_boot.c", boot)
    update(root / "engine/g3d/hw3d.c", geometry)
    update(root / "cmake/dsaddr.cmake", configure, "shown", "out", "arm9/gfl_use.c")
    update(root / "cmake/overlays.cmake", configure, "rel", "copy", "ov021/fieldmap.c")


if __name__ == "__main__":
    if sys.argv[1] == "--generated":
        path = Path(sys.argv[2])
        update(path, translated, path.name)
    else:
        patch(Path(sys.argv[1]))
