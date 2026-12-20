"""Specialize the generated model command path without changing game sources."""
from pathlib import Path
import sys

HEADER = '#include "system/mapfast/options.h"\n'


def once(src, old, new):
    if src.count(old) != 1:
        raise ValueError(f"Unexpected map draw anchor {old!r}")
    return src.replace(old, new)


def generated(src, name):
    if name == 'nns_g3d_ge.c' and 'system/mapfast/dispatch.inc' not in src:
        src += '\n#include "system/mapfast/dispatch.inc"\n'
    if HEADER in src:
        return src
    if name == 'nns_g3d_ge.c':
        # Preserve the real command-buffer protocol. Only the final pair
        # of raw FIFO operations is replaced when we're not buffering.
        port = "    *((u32 *)bw_ds_ptr(0x04000400u)) = cmd;"
        src = once(src, port, """    if (CTR_MAP_ACTIVE && ctr_map_command(cmd, params, n)) return;
""" + port)
        # All four Eidos DMA variants are synchronous sends with the same
        # completion callback. Keep the first-use TWL detection side effect.
        busy = "    gNnsG3dGeState.busy = 1;"
        src = once(src, busy, busy + """
    if (CTR_MAP_ACTIVE) {
        (void)OS_IsRunOnTwl();
        g3d_hw_fifo_send(src, sz & ~3u);
        NNSi_G3dGeSendDLDone((void *)&gNnsG3dGeState.busy);
        return;
    }""")
    elif name == 'nns_g3d_sbc.c':
        marker = "void NNSi_G3dSbcRun(NNSG3dRS *pRS)\n{"
        src = once(src, marker, '#include "system/mapfast/static.inc"\n' + marker)
        # The host pair test also patches the isolated dispatch function.
        if "NNS_G3dDraw(" in src:
            draw = "void NNSi_G3dRenderObjRunSbc(NNSG3dRS *pRS, NNSG3dRenderObj *pRenderObj)\n{"
            src = once(src, draw, '#include "system/mapfast/program.inc"\n' + draw)
            run = "    NNSi_G3dSbcRun(pRS);"
            src = once(src, run, """    if (CTR_VISTA_ACTIVE && ctr_vista_in_map && pRenderObj->anmMat) {
        if (!ctr_vista_mixed(pRS)) {
            if (ctr_collect) ++ctr_vista_fallback;
            NNSi_G3dSbcRun(pRS);
        }
    } else NNSi_G3dSbcRun(pRS);""")
            state = "    if (gCurrentRS != 0) {"
            src = once(src, state, """    if (CTR_VISTA_ACTIVE && ctr_vista_in_map && !gCurrentRS && !pRenderObj->anmMat) {
        if (ctr_vista_draw(pRenderObj)) return;
        if (ctr_collect) ++ctr_vista_fallback;
    }
""" + state)
        dispatch = "        gSbcFuncTable[cmd & 0x1f](pRS, cmd & 0xe0u);"
        src = once(src, dispatch, """        if (CTR_MAP_ACTIVE && (cmd & 0x1f) == NNS_G3D_SBC_MAT &&
            ctr_map_static_pair(pRS,cmd)) continue;
""" + dispatch)
    else:
        raise ValueError(name)
    return HEADER + src


def configure(src):
    script = "${CTR_ROOT}/system/mapfast/patch.py"
    if script in src:
        return src
    marker = "        set_source_files_properties(${out} PROPERTIES"
    return once(src, marker, '''        if(shown STREQUAL "src/game/arm9/nns_g3d_ge.c" OR shown STREQUAL "src/game/arm9/nns_g3d_sbc.c")
            add_custom_command(OUTPUT ${out} APPEND
                COMMAND ${Python3_EXECUTABLE} ${CTR_ROOT}/system/mapfast/patch.py --generated ${out}
                DEPENDS ${CTR_ROOT}/system/mapfast/patch.py)
        endif()
''' + marker)


def patch(root):
    cmake = root / "cmake/dsaddr.cmake"
    cmake.write_text(configure(cmake.read_text()))
    for filename, header in (("sdk/dsmem.c", "window"), ("engine/g3d/hw3d.c", "submit")):
        path = root / filename
        src = path.read_text()
        inc = f'#include "system/mapfast/{header}.inc"'
        if inc not in src:
            if f'system/cells/{header}.inc' not in src:
                raise ValueError("Apply the cell patch before mapfast")
            path.write_text(src + inc + '\n')


if __name__ == "__main__":
    if sys.argv[1] == "--generated":
        path = Path(sys.argv[2])
        path.write_text(generated(path.read_text(), path.name))
    else:
        patch(Path(sys.argv[1]))
