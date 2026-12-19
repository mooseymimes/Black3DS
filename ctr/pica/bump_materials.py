"""Regenerate the surface signature list from the local game's extracted data.

Run python3 ctr/pica/bump_materials.py PATH/TO/extract/data. No texture data
or game resources are copied to the output. Only the sorted RGB signatures
are needed at runtime. The runtime must still check polygon mode and opacity.
"""
import argparse
from collections import defaultdict
from functools import lru_cache
from pathlib import Path
import re
import struct

ARCHIVES = ("a/0/1/4", "a/1/7/6")
# Match explicit names for paths, roofs, masonry, steps, floors, fences and
# wooden platforms. Generic house atlases may contain glass or lights. Only
# include the separately textured Nuvema sections with known window cutouts.
# tt_h04 and t1h04 are aliases for the same decoded texture.
GROUND = re.compile(
    r"michi|grass|yamagrs|road|tile|yuka|floor|stair|kaidan|step|dansa|slope|"
    r"sand|suna|gake|cliff|doukutu|rock|(?:^|_)(?:ishi|isi|iwa)(?:[\d_.]|$)"
)
STRUCTURE = re.compile(
    r"yane|roof|kabe|wall|pillar|hashira|hasira|bridge|hashi|ashiba|"
    r"fence|saku|wood|plank|brick|stone|(?:^|_)block\d|^t1h(?:03|04|y1)$|^tt_h04$"
)
OTHER = re.compile(
    r"mizu|kawa|water|sea|shore|taki|nagare|ike|ice|kage|shadow|test|sky|"
    r"ue_grass|kusa|plant|leaf|hana|tree|glass|win|mado|light|lamp|glow|"
    r"sign|warp|door|post|yukamat|curtain|screen|logo|billboard"
)


def eligible(name):
    name = name.lower()
    return not OTHER.search(name) and bool(GROUND.search(name) or STRUCTURE.search(name))


def u16(data, pos):
    return struct.unpack_from("<H", data, pos)[0]


def u32(data, pos):
    return struct.unpack_from("<I", data, pos)[0]


def blocks(path):
    """Each NARC member in these two archives contains a BTX0 with one TEX0."""
    data = path.read_bytes()
    if data[:4] != b"NARC" or data[16:20] != b"BTAF":
        raise ValueError(f"Expected a Nitro archive at {path}")
    fnt = 16 + u32(data, 20)
    img = fnt + u32(data, fnt + 4)
    if data[fnt:fnt+4] != b"BTNF" or data[img:img+4] != b"GMIF":
        raise ValueError(f"Missing archive sections in {path}")
    for index in range(u16(data, 24)):
        start, end = struct.unpack_from("<II", data, 28 + 8 * index)
        btx = data[img+8+start:img+8+end]
        if btx[:4] != b"BTX0" or u16(btx, 14) != 1:
            raise ValueError(f"Expected a BTX0 in {path}, member {index}")
        tex = btx[u32(btx, 16):]
        if tex[:4] != b"TEX0" or u32(tex, 4) > len(tex):
            raise ValueError(f"Invalid TEX0 in {path}, member {index}")
        yield tex[:u32(tex, 4)]


def dictionary(tex, start, stride):
    """Nitro resource dictionary with fixed-size records and 16-byte names."""
    count = tex[start + 1]
    stop = start + u16(tex, start + 2)
    entry = start + 8 + 4 * (count + 1)
    names = stop - count * 16
    if (stop > len(tex) or u16(tex, entry) != stride or
            entry + 4 + count * stride > names):
        raise ValueError("Invalid texture dictionary")
    items = {}
    for i in range(count):
        name = tex[names+16*i:names+16*i+16].partition(b"\0")[0].decode("ascii")
        items[name] = u32(tex, entry + 4 + stride * i)
    return items, stop


@lru_cache(maxsize=8192)
def signature(width, height, fmt, pixels, palette):
    """Match field_fx.inc ctr_fx_signature and Eidos g3d_bgr555 exactly."""
    colors = []
    for (packed,) in struct.iter_unpack("<H", palette):
        colors.append(sum((((packed >> (5 * j)) & 31) * 255 // 31) << (8*j)
                          for j in range(3)))
    bits = 1 << (fmt - 1)
    mask = (1 << bits) - 1
    h = 2166136261 ^ width ^ (height << 10) ^ (fmt << 20)
    for byte in pixels:
        for shift in range(0, 8, bits):
            rgb = colors[(byte >> shift) & mask]
            h = (((h << 9 | h >> 23) ^ rgb) * 16777619) & 0xffffffff
    return h


def textures(tex):
    records, pal_pos = dictionary(tex, 0x3c, 8)
    palettes, _ = dictionary(tex, pal_pos, 4)
    pixels, colors = u32(tex, 0x14), u32(tex, 0x24)
    for name, rec in records.items():
        fmt = (rec >> 26) & 7
        if fmt not in (2, 3, 4):
            continue
        # Require the texture's own palette name. The game can legitimately
        # share palettes, so the two dictionaries need not be in the same order.
        pal = palettes.get(name + "_pl", palettes.get(name))
        if pal is None:
            continue
        w, h = 8 << ((rec >> 20) & 7), 8 << ((rec >> 23) & 7)
        bits = 1 << (fmt - 1)
        off = pixels + (rec & 65535) * 8
        pos = colors + (pal & 65535) * 8
        size = w * h * bits // 8
        if off+size > colors or pos >= len(tex):
            raise ValueError(f"Invalid data offset for {name}")
        # Some atlases share a short final palette. Only accessed indices
        # need to be present. Colour zero keeps its RGB even when keyed.
        sig = signature(w, h, fmt, tex[off:off+size], tex[pos:pos+(2 << bits)])
        yield name, sig


def materials(root):
    selected, other = defaultdict(set), set()
    for path in ARCHIVES:
        for block in blocks(root / path):
            for name, sig in textures(block):
                if eligible(name):
                    selected[sig].add(name)
                else:
                    other.add(sig)
    # An excluded texture sharing exactly the same decoded RGB, dimensions
    # and format has priority. Never apply relief to an ambiguous material.
    return {sig: names for sig, names in selected.items() if sig not in other}


def render(table):
    if not table:
        raise ValueError("No eligible surfaces found")
    lines = [
        "/* Generated by bump_materials.py from both field texture archives.",
        " * Sorted ctr_fx_signature values for known surface materials. */",
        "static int ctr_bump_material(unsigned signature)",
        "{",
        "    static const unsigned materials[] = {",
    ]
    keys = sorted(table)
    for i in range(0, len(keys), 6):
        lines.append("        " + ", ".join(f"0x{k:08x}u" for k in keys[i:i+6]) + ",")
    lines += [
        "    };",
        "    unsigned lo=0, hi=sizeof(materials)/sizeof(*materials);",
        "    while (lo<hi) {",
        "        unsigned mid=(lo+hi)/2;",
        "        if (materials[mid]==signature) return 1;",
        "        if (materials[mid]<signature) lo=mid+1;",
        "        else hi=mid;",
        "    }",
        "    return 0;",
        "}",
    ]
    return "\n".join(lines)+"\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    parser.add_argument("--check", action="store_true", help="verify the existing include")
    args = parser.parse_args()
    table = materials(args.data)
    output = Path(__file__).with_suffix(".inc")
    text = render(table)
    if args.check:
        if output.read_text() != text:
            raise SystemExit("Surface signatures are out of date")
    else:
        with output.open("w", encoding="ascii", newline="\n") as stream:
            stream.write(text)
    print(f"{len(table)} unique surface signatures for {len(set.union(*table.values()))} texture names")
