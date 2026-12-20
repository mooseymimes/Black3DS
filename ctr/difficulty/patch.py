"""Compile the bundled Hard AI project as ARM11 C."""
from pathlib import Path
import shutil
import sys

sys.dont_write_bytecode = True
from expert.patch import apply
from hard_inputs import HARD, generate_ai_tables


BINDINGS = (
    ("Main_PokeIDToPos", 0x021B8D8C),
    ("Main_PosToClient", 0x021B8CFC),
    ("Main_GetServerFlow", 0x021BA820),
    ("PokeCon_GetParty", 0x021B9AF8),
    ("Party_GetCount", 0x021B9B94),
    ("Party_GetMember", 0x021B9C00),
    ("Party_CountAlive", 0x021B9B98),
    ("Mon_Get", 0x021D59B4),
    ("Mon_GetRealStat", 0x021D58A8),
    ("Mon_GetPokeID", 0x021D5440),
    ("Mon_GetSpecies", 0x021D5444),
    ("Mon_GetMoveCount", 0x021D5448),
    ("Mon_GetMove", 0x021D54C0),
    ("Mon_GetMovePP", 0x021D5584),
    ("Mon_SplitType", 0x021D57A8),
    ("Mon_GetHeldItem", 0x021D5B40),
    ("Mon_CanBattle", 0x021D5B7C),
    ("Mon_IsFainted", 0x021D5B68),
    ("Mon_GetStatus", 0x021D62A8),
    ("Mon_HasCondition", 0x021D62C4),
    ("Mon_GetCondData", 0x021D6314),
    ("Mon_GetCondCounter", 0x021D631C),
    ("Mon_GetPrevMove", 0x021D67A8),
    ("Mon_GetConsecutive", 0x021D679C),
    ("Mon_HasSubstitute", 0x021D6D7C),
    ("CondData_GetParam", 0x021E8B80),
    ("Field_GetWeather", 0x021EF884),
    ("Field_CheckEffect", 0x021EF948),
    ("SF_GetTurnCount", 0x021C8138),
    ("SF_IsSideEffectActive", 0x021C82C4),
    ("SF_SimDamage", 0x021C7E14),
    ("MtRand", 0x0203F0A8),
)

CMAKE = r"""
set(ctr_ai "${CMAKE_CURRENT_SOURCE_DIR}/ctr_ai")
foreach(unit btl_client btl_main btl_server_flow)
    set(ctr_battle_unit "${CMAKE_BINARY_DIR}/ovl/boot/src/src/game/ov093/${unit}.c")
    add_custom_command(OUTPUT "${ctr_battle_unit}" APPEND
        COMMAND ${Python3_EXECUTABLE} "${CTR_ROOT}/difficulty/hooks.py" "${ctr_battle_unit}"
        DEPENDS "${CTR_ROOT}/difficulty/hooks.py")
endforeach()
target_sources(eidos_boot PRIVATE
    "${CTR_ROOT}/difficulty/bridge.c" "${ctr_ai}/movedata.c"
    "${ctr_ai}/damage.c" "${ctr_ai}/decide.c" "${ctr_ai}/plan.c" "${ctr_ai}/strategy.c")
set_property(SOURCE "${CTR_ROOT}/difficulty/bridge.c" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${ctr_ai}" "${ALETHEIA_ROOT}/src/game" "${CMAKE_BINARY_DIR}/ovl/boot/include")
set_property(SOURCE "${CTR_ROOT}/difficulty/bridge.c" APPEND PROPERTY COMPILE_OPTIONS
    -Werror=implicit-function-declaration -Werror=incompatible-pointer-types)
"""


def stage(dest, build):
    dest.mkdir(exist_ok=True)
    for name in ("ai.h", "damage.c", "decide.c", "plan.c", "plan.h", "strategy.c", "strategy.h", "tactics.inc"):
        shutil.copyfile(HARD / name, dest / name)
    generate_ai_tables(dest, build)
    apply(dest)
    # Resolve the adapter's named getters through Aletheia's symbol table.
    # ov093.h in the port redirects each to its compiled overlay function.
    symbols = {}
    for line in (build / "aletheia/layout/function_addrs.tsv").read_text().splitlines()[1:]:
        region, address, name, *_ = line.split("\t")
        if region in ("arm9", "ov093"):
            symbols[int(address, 0)] = name
    helpers = (HARD / "battle_view.inc").read_text()
    bindings = [f"#define {key} {symbols[addr]}" for key, addr in BINDINGS]
    (dest / "battle_view.inc").write_text("\n".join(bindings) + "\n" + helpers)


if __name__ == "__main__":
    src, build = map(Path, sys.argv[1:])
    stage(src / "ctr_ai", build)
    cmake = src / "CMakeLists.txt"
    if CMAKE not in cmake.read_text():
        with cmake.open("a") as f:
            f.write(CMAKE)
