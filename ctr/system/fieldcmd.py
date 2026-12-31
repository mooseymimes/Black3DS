"""Complete the English field VM's pointer metadata in the private Eidos build."""
from pathlib import Path
import struct
import sys

TABLE = 0x0217062C
BASE = 0x02155160
COUNT = 609

# Aletheia renamed these handlers after the pinned Eidos listed them.
RENAMED = {
    "SCRIPT_WORK_CmdSetProcAction": "SCRIPT_WORK_CmdSetPendingScript",
    "SCRCMD_SAVEANIME_Start": "SCRCMD_StartDiveWarp",
    "SYMBOL_MAP_ScrCmdSetSubscreenMode": "SYMBOL_MAP_ScrCmdChangeWeather",
    "SCRCMD_StartFld3dCiByVar": "SCRCMD_StartFld3dCiPartyPoke",
    "SCRCMD_RunFld3dCiMain": "SCRCMD_StartFld3dCiObjFlyAway",
}


def field_commands(build):
    data = (build / "assets/overlays_dec/y9_0010.bin").read_bytes()
    return struct.unpack_from(f"<{COUNT}I", data, TABLE - BASE)


def patch(src, build):
    tools = src / "tools"
    sys.path.insert(0, str(tools))
    import armdata

    # data_objects.json labels some function pointers as integer fields when
    # multiple overlays share a DS address. Only fill gaps in this typed table.
    root = build / "aletheia"
    objects = armdata.load_data_objects(str(root), "ov010")[1]
    known = dict(pair for obj in objects for pair in armdata.object_pointer_words(obj))
    names = {}
    for line in (tools / "scene_cmds.tsv").read_text().splitlines():
        if line.startswith("c\t"):
            _, op, name, *_ = line.split("\t")
            names[int(op)] = RENAMED.get(name, name)
    symbols = set()
    for line in (root / "layout/function_addrs.tsv").read_text().splitlines()[1:]:
        region, addr, name, isa, *_ = line.split("\t")
        if region.startswith("ov") and isa == "thumb":
            symbols.add((int(addr, 0) | 1, name))

    missing = {}
    for op, target in enumerate(field_commands(build)):
        slot = TABLE + 4 * op
        if (names[op] == "-") != (target == 0) or known.get(slot, target) != target:
            raise ValueError(f"Field command {op} does not match the supplied layout")
        if target and slot not in known:
            if (target, names[op]) not in symbols:
                raise ValueError(f"No verified field handler for {op} at {target:#x}")
            missing[slot] = (target, names[op])

    # Use named trampolines so ovlink selects the field handler's two-argument
    # signature even when a different overlay defines a function here too.
    path = tools / "ovlink.py"
    text = path.read_text()
    anchor = "        for loc in sorted(words):"
    generic = '                    name = "func_%08X" % e\n                    self.tramps.setdefault(name, e)'
    if text.count(anchor) != 1 or text.count(generic) != 1:
        raise RuntimeError("Unexpected Eidos overlay generator")
    text = text.replace(anchor, f"""        field_cmds = {missing!r} if ov.id == 10 else {{}}
        for slot, (target, _) in field_cmds.items():
            if words.setdefault(slot, target) != target:
                raise ValueError("Field script pointer conflict at %08x" % slot)
{anchor}""")
    text = text.replace(generic, '''                    name = field_cmds[loc][1] if loc in field_cmds else "func_%08X" % e
                    if self.tramps.setdefault(name, e) != e:
                        raise ValueError("Conflicting overlay function " + name)''')
    path.write_text(text)
    print(f"Field VM: added {len(missing)} missing relocations across {COUNT} slots")


if __name__ == "__main__":
    patch(*[Path(arg).resolve() for arg in sys.argv[1:]])
