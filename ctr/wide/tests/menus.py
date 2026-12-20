"""Check menu graphics mappings in the private workspace printed by build.sh."""
from pathlib import Path
import re
import sys


def check(workspace):
    build = workspace / "build"
    overlays = build / "ovl/boot/src"
    game = overlays / "src/game"
    arm9 = build / "dsaddr/game/arm9"
    failures = []

    def expect(path, label, pattern, count=1):
        source = path.read_text()
        found = len(re.findall(pattern, source))
        if found != count:
            failures.append(f"{path.relative_to(build)}: {label} expected {count}, found {found}")

    search = game / "ov210/zknsearch_main.c"
    for reg, prefix in (("ra", ""), ("rb", "DB_")):
        expect(search, f"mapped {reg} blend register",
               rf"\b{reg}\s*=\s*[^;]*bw_ds_ptr\(\s*REG_{prefix}BLDCNT_ADDR\s*\)")
        expect(search, f"brightness relative to {reg}",
               rf"GXx_SetMasterBrightness_\([^;]*\b{reg}\s*\+\s*0x1c\b")

    expect(game / "ov018/intrude_subdisp.c", "subscreen palette clear",
           r"MIi_CpuClear16\([^;]*bw_ds_ptr\(\s*HW_DB_BG_PLTT\s*\)")
    # The similarly named blend helpers already map their registers. Check
    # this function in isolation so their accesses cannot mask a regression.
    blend = re.search(r"^void DWCi_WindowG2x_ChangeBlendBrightness_\([^;{]+\)\s*\{(.*?)^\}",
                      (arm9 / "g2.c").read_text(), re.MULTILINE | re.DOTALL)
    if not blend:
        failures.append("g2.c: missing DWCi brightness helper")
    else:
        for offset, count in (("", 3), (r"\+\s*4", 2)):
            found = len(re.findall(rf"bw_ds_ptr\(\s*addr\s*{offset}\s*\)", blend[1]))
            if found != count:
                reg = "BLDY" if offset else "BLDCNT"
                failures.append(f"g2.c: DWCi {reg} expected {count} mapped accesses, found {found}")
    for bank in ("BG", "OBJ"):
        expect(arm9 / "gx_vramcnt.c", f"sub {bank} bank state",
               rf"GX_DisableBankForSub{bank}\(void\)\s*\{{[^;]*"
               rf"disableBankForX_\(\s*&gGXState\.vramCnt\.sub_{bank.lower()}\s*\)")
    for prefix, base in (("", "0x07000000u"), ("DB_", "0x07000400u")):
        expect(arm9 / "nns_g2d_oam_manager.c", f"HW_{prefix}OAM copy",
               rf"MIi_CpuCopy16\([^;]*bw_ds_ptr\(\s*{base}\s*\+\s*offset\s*\)")
        palette = rf"bw_ds_ptr\(\s*HW_{prefix}OBJ_PLTT\s*\+\s*"
        album = game / "ov121/mystery_album.c"
        expect(album, f"HW_{prefix}OBJ_PLTT byte offset", palette + r"byteOffset\s*\)")
        for owner in ("ui", "album->ui"):
            expect(album, f"HW_{prefix}OBJ_PLTT {owner} palette",
                   palette + rf"(?:\(u32\)\s*)?CLACT_GetPaletteVramAddress\(\s*{owner}->")

    expect(game / "ov123/gsync_disp.c", "Game Sync icon copies",
           r"MI_CpuCopy8\([^;]*bw_ds_ptr\(\s*(?:0x0?6400000[uU]?|HW_OBJ_VRAM)"
           r"\s*\+\s*imageProxy\.characterBase\s*\)", 2)
    expect(overlays / "port/patch_ov121_mystery.c", "Mystery Gift blend register",
           r"G2x_SetBlendAlpha_\([^;]*bw_ds_ptr\(\s*0x04000050u\s*\)")

    if failures:
        raise SystemExit("Menu address checks failed\n" + "\n".join(failures))
    print("Pokédex, subscreen, brightness, VRAM, OAM, Mystery Gift and Game Sync checks passed")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
