"""Check linked menu and field callbacks against the local overlay images."""
import json
from pathlib import Path
import re
import struct
import sys


# These tables must be complete even if the generator omits a relocation.
TABLES = {
    170: ("PC storage", 0x021EFA7C, 105),
    173: ("move reminder", 0x021B81D0, 3),
    180: ("Hall of Fame", 0x021B814C, 10),
    195: ("evolution", 0x02208C40, 3),
}
OVERLAYS = (10, 21, 70, 91, 131, 170, 171, 173, 180, 195, *range(206, 213))


def check(workspace):
    layout = workspace / "aletheia/layout/data_objects.json"
    regions = json.loads(layout.read_text())["regions"]
    total = 0
    for number in OVERLAYS:
        region = f"ov{number:03}"
        base = int(regions[region]["base"], 16)
        name = f"y9_{number:04}.bin"
        image = workspace / "assets/overlays_dec" / name
        if not image.exists():
            image = workspace / "assets/overlays" / name
        data = image.read_bytes()
        link = (workspace / f"build/ovl/boot/{region}_link.c").read_text()
        stubs = set(re.findall(r"void (\w+)\(void\)\s*\{\s*bw_ovl_stub", link))
        table = link.split("k_funcs[] = {", 1)[1].split("};", 1)[0]
        entries = re.findall(r'\{\s*(0x\w+?)u,\s*(?:\(BwDataFn\))?(\w+),\s*"\w+"\s*\}', table)
        rows = re.findall(r"\{\s*(0x\w+?)u,\s*(0x\w+?)u,\s*BW_DATA_RELOC_CODE,\s*(\d+)\s*\}", link)
        if len(rows) != link.count("BW_DATA_RELOC_CODE,") or (not rows and number != 206):
            raise ValueError(f"{region} has missing or unrecognized code relocations")

        slots = set()
        for slot, target, index in rows:
            address, value = int(slot, 16), int(target, 16)
            if address in slots or not 0 <= address - base <= len(data) - 4:
                raise ValueError(f"{region} invalid relocation slot {slot}")
            slots.add(address)
            word, = struct.unpack_from("<I", data, address - base)
            dest, symbol = entries[int(index)]
            if word != value or int(dest, 16) != value or symbol in stubs or symbol.startswith("bw_trap_"):
                raise ValueError(f"{region} invalid callback {slot} to {symbol}")
        if number in TABLES:
            label, start, count = TABLES[number]
            missing = set(range(start, start + count * 4, 4)) - slots
            if missing:
                raise ValueError(f"{label} is missing a callback at {min(missing):#x}")
        total += len(slots)
    print(f"Verified {total} callback relocations in {len(OVERLAYS)} overlays")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
