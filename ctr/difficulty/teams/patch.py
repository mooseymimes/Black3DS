"""Embed only Hard AI's standard trainer parties in a private Black3DS build."""
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from hard_inputs import ArchiveView

COUNT = 615
RECORD = "a/0/9/2"
PARTY = "a/0/9/3"
STRIDES = (8, 16, 10, 18)
ITEMS, MOVES = 627, 560  # English Black a/0/2/4 and a/0/2/1


def load(assets):
    import tier1
    import trainers
    from ndsrom import Narc

    rom = ArchiveView(assets)
    rows = trainers.load(rom)
    tier1.apply(rom, rows, tier2=True)
    trainers.save(rom, rows)
    for name in (RECORD, PARTY):
        base = Narc.parse((assets / "data" / name).read_bytes()).files
        mod = Narc.parse(rom.get_file(name)).files
        if len(base) != COUNT + 1 or len(mod) < len(base) or base[0] != mod[0]:
            raise ValueError(f"Unexpected trainer table {name}")
        yield base[1:], mod[1:len(base)]


def trainer(i, orig, hard, party, upgraded):
    # The game allocates exactly 0x14 and 0x6c bytes in TR_TOOL_BuildParty.
    # Validate both strides and retain every member's identity and order.
    if (len(orig) != 20 or len(hard) != 20 or orig[0] > 3 or hard[0] not in (1, 3)
            or not 1 <= orig[3] <= 6 or orig[1:4] != hard[1:4] or orig[16:] != hard[16:]):
        raise ValueError(f"Bad trainer record {i}")
    a, b = STRIDES[orig[0]], STRIDES[hard[0]]
    if len(party) != orig[3] * a or len(upgraded) != hard[3] * b:
        raise ValueError(f"Bad party size for trainer {i}")
    if max(struct.unpack_from("<4H", hard, 4)) >= ITEMS:
        raise ValueError(f"Bad bag item for trainer {i}")
    for j in range(orig[3]):
        # Only the IV byte, held item and moves can differ within a slot.
        mon = upgraded[j*b:(j+1)*b]
        if party[j*a+1:j*a+8] != mon[1:8]:
            raise ValueError(f"Changed roster for trainer {i}, slot {j}")
        if hard[0] == 3 and struct.unpack_from("<H", mon, 8)[0] >= ITEMS:
            raise ValueError(f"Bad held item for trainer {i}, slot {j}")
        moves = struct.unpack("<4H", mon[-8:])
        if not any(moves) or max(moves) >= MOVES:
            raise ValueError(f"Bad move for trainer {i}, slot {j}")
    # Keep the original AI flags and script-linked metadata. Only replace
    # the stride selector and the four bag items, plus the party itself.
    return hard[:1] + orig[1:4] + hard[4:12] + orig[12:]


def array(name, values, kind="unsigned char"):
    rows = (",".join(map(str, values[i:i+20])) for i in range(0, len(values), 20))
    return f"static const {kind} {name}[] = {{\n" + ",\n".join(rows) + "\n};\n"


def generate(assets):
    records, parties = load(assets)
    data, members, offsets = bytearray(), bytearray(), [0]
    for i, args in enumerate(zip(*records, *parties), 1):
        data.extend(trainer(i, *args))
        members.extend(args[-1])
        offsets.append(len(members))
    if len(members) > 65535:
        raise ValueError("Trainer parties exceed 16-bit offsets")
    return (array("ctr_records", data) + array("ctr_parties", members) +
            array("ctr_offsets", offsets, "unsigned short"))


# Redirect only the reads made by TR_TOOL_LoadTrainerInfo and TR_TOOL_BuildParty.
# Field scripts, the original table readers, and other archives are untouched.
CMAKE = """
set(ctr_trainer_unit "${EIDOS_BOOT_DIR}/unit/src_game_arm9_tr_tool.c")
if(NOT ctr_trainer_unit IN_LIST EIDOS_BOOT_WRAPPERS)
    message(FATAL_ERROR "Missing ARM9 trainer party loader")
endif()
set_property(SOURCE "${ctr_trainer_unit}" APPEND PROPERTY COMPILE_DEFINITIONS
    TPOKE_DATA_ReadRecord=ctr_trainer_record TPOKE_DATA_ReadParty=ctr_trainer_party)
target_sources(eidos_boot PRIVATE "${CTR_ROOT}/difficulty/teams/teams.c")
"""


def patch(root, build):
    header = root / "sdk/ctr_trainer_data.h"
    data = generate(build / "assets")
    if not header.exists() or header.read_text() != data:
        header.write_text(data)
    cmake = root / "CMakeLists.txt"
    text = cmake.read_text()
    if CMAKE not in text:
        cmake.write_text(text + CMAKE)
    print(f"Embedded {COUNT} trainer teams for Hard and Expert")


if __name__ == "__main__":
    patch(Path(sys.argv[1]), Path(sys.argv[2]))
