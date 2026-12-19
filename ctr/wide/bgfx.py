"""Track the battle VM's temporary replacement of BG3 with a move effect."""
from pathlib import Path
import sys


CMAKE = r"""
foreach(unit ov094/btlv_effvm ov093/btlv_scu)
    set(bgfx_source "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/${unit}.c")
    add_custom_command(OUTPUT "${bgfx_source}" APPEND
        COMMAND ${Python3_EXECUTABLE} -B "${CTR_ROOT}/wide/bgfx.py" "${bgfx_source}"
        DEPENDS "${CTR_ROOT}/wide/bgfx.py")
endforeach()
"""


def hook(path):
    source = path.read_text()
    marker = "/* Black3DS battle BG3 ownership */"
    if marker in source:
        return

    def after(anchor, call):
        nonlocal source
        if source.count(anchor) != 1:
            raise ValueError(f"Missing or ambiguous BG3 hook in {path}: {anchor}")
        source = source.replace(anchor, anchor + "\n    " + call)

    if path.name == "btlv_effvm.c":
        # CmdSetBgLayerEnable also sets gfxReloadPending, but doesn't
        # upload any artwork. Only the move's own graphics upload counts.
        after("    BTLV_BG_SetScroll(BTLV_EFFECT_GetBg(), 0, 0);",
              "ctr_bgfx_load((unsigned)fileId);")
        after("int BTLV_EFFVM_ReleaseScriptResources(struct ScriptVm *vm, BtlvEffVmWork *work)\n{",
              "ctr_bgfx_clear();")
    elif path.name == "btlv_scu.c":
        after("    BG_SYS_InitBgLayer(3, &gBtlvScuBgTemplateBack, 0);", "ctr_bgfx_clear();")
        after("void BTLV_SCU_ReloadGraphics(const BtlvScu *scu)\n{", "ctr_bgfx_clear();")
    else:
        raise ValueError(path)
    path.write_text(marker + "\nextern void ctr_bgfx_load(unsigned);\n"
                    "extern void ctr_bgfx_clear(void);\n" + source)


if __name__ == "__main__":
    target = Path(sys.argv[1])
    if target.is_dir():
        cmake = target / "CMakeLists.txt"
        if CMAKE not in cmake.read_text():
            with cmake.open("a") as out:
                out.write(CMAKE)
    else:
        hook(target)
