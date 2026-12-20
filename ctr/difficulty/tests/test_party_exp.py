"""Host checks for Party EXP. Run with ALETHEIA_SOURCE set as for build.sh.

Use --capture FILE.png to save the native 256x192 preference page.
All generated game code and test preferences stay in the temporary folder.
"""
import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zlib

here = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(here.parent))
from hooks import hook


def definition(text, name):
    # The unmodified game has prototypes and definitions in the same unit.
    pattern = rf"^(?:int|void|u32) {name}\([^;{{]*\)\s*\{{.*?^\}}"
    matches = re.findall(pattern, text, re.MULTILINE | re.DOTALL)
    if len(matches) != 1:
        raise ValueError(f"Expected one definition of {name}, found {len(matches)}")
    return matches[0]


def native_exp(game, scratch):
    unit = scratch / "btl_server_flow.c"
    original = (game / unit.name).read_text()
    unit.write_text(original)
    hook(unit)
    patched = unit.read_text()
    hook(unit)
    assert unit.read_text() == patched
    calc = (game / "btl_calc.c").read_text()
    pokemon = (game / "btl_pokeparam.c").read_text()
    bridge = (here.parent / "bridge.c").read_text()
    client = scratch / "btl_client.c"
    original_client = (game / client.name).read_text()
    client.write_text(original_client)
    hook(client)
    patched_client = client.read_text()
    assert definition(patched_client, "BTL_CLIENT_StepGiveExp") == definition(original_client, "BTL_CLIENT_StepGiveExp")
    share = "BTL_SERVER_FLOW_CalcPartyExpShares"
    units = [
        definition(bridge, "ctr_team_exp_enabled"),
        definition(bridge, "ctr_exp_summary"),
        definition(patched_client, "BTL_CLIENT_StepShowSideMessage"),
        definition(pokemon, "BTL_POKEPARAM_IsFainted"),
        definition(pokemon, "BTL_POKEPARAM_IsAbleToBattle"),
        definition(calc, "BTL_CALC_CalcDefeatExp"),
        definition(calc, "BTL_CALC_MulRatio"),
        definition(patched, "BTL_SERVER_FLOW_CalcLevelScaledExp"),
        definition(original, share).replace(share, "original_shares", 1),
        definition(patched, share),
        definition(patched, "BTL_SERVER_FLOW_ApplyPartyExp"),
    ]
    assert "ctr_team_exp_enabled" in units[-2]
    (scratch / "native_exp.inc").write_text("\n".join(units))


def save_page(path, raw):
    def chunk(tag, contents):
        return (struct.pack(">I", len(contents)) + tag + contents +
                struct.pack(">I", zlib.crc32(tag + contents)))

    assert len(raw) == 256 * 192 * 4
    lines = b"".join(b"\0" + raw[i:i+1024] for i in range(0, len(raw), 1024))
    header = struct.pack(">IIBBBBB", 256, 192, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(lines)) + chunk(b"IEND", b""))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--capture", type=Path)
    cli.add_argument("--ui-only", action="store_true", help="No Aletheia checkout required")
    args = cli.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        scratch = Path(tmp).resolve()
        cc = [os.environ.get("CC", "gcc"), "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror",
              "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
              "-I", scratch, "-I", here.parents[1] / "present"]

        def test(name, *flags):
            exe = scratch / name
            subprocess.run([*cc, here / (name + ".c"), *flags, "-o", exe], cwd=scratch, check=True)
            subprocess.run([exe], cwd=scratch, check=True)

        test("party_exp_ui")
        if args.capture:
            save_page(args.capture, (scratch / "party-exp.rgba").read_bytes())
            save_page(args.capture.with_name(args.capture.stem+"-qol.png"), (scratch / "qol.rgba").read_bytes())
        if not args.ui_only:
            source = Path(os.environ.get("ALETHEIA_SOURCE", here.parents[3] / "aletheia-main"))
            native_exp(source / "src/game/ov093", scratch)
            test("party_exp", "-DCTR_LAB", "-lm")


if __name__ == "__main__":
    main()
