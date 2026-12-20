"""Build the private Lab catalog from Black's extracted icon archive and Hard's Lab data."""
from pathlib import Path
import re
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "difficulty"))
from hard_inputs import ArchiveView

COUNT, MOVES, ITEMS = 649, 560, 627
CMAKE = '\ntarget_sources(eidos_boot PRIVATE "${CTR_ROOT}/lab/teams.c")\n'


def icon(raw):
    """Read frame 0 of the 32x64, 4bpp tiled NCGR. Trim transparent margins."""
    if len(raw) != 1072 or raw[:4] != b"RGCN" or raw[16:20] != b"RAHC":
        raise ValueError("Unexpected Black party icon")
    frame = raw[48:560]
    pixels = []
    for y in range(32):
        row = []
        for x in range(32):
            tile = y // 8 * 4 + x // 8
            pair = frame[tile * 32 + y % 8 * 4 + x % 8 // 2]
            row.append((pair >> (4 * (x % 2))) & 15)
        pixels.append(row)
    rows = [y for y in range(32) if any(pixels[y])]
    cols = [x for x in range(32) if any(row[x] for row in pixels)]
    if not rows:
        raise ValueError("Empty Black party icon")
    width, height = cols[-1] - cols[0] + 1, rows[-1] - rows[0] + 1
    packed = bytearray()
    for row in pixels[rows[0]:rows[-1]+1]:
        line = row[cols[0]:cols[-1]+1] + [0]
        packed.extend(line[x] | (line[x+1] << 4) for x in range(0, width, 2))
    return width, height, packed


def palette(raw):
    if raw[:4] != b"RLCN" or raw[16:20] != b"TTLP":
        raise ValueError("Unexpected Black icon palette")
    colors = []
    for i, entry in enumerate(struct.unpack_from("<48H", raw, 40)):
        rgba = 0xff000000
        for channel in range(3):
            value = (entry >> (channel * 5)) & 31
            rgba |= (value * 255 // 31) << (channel * 8)
        colors.append(rgba if i % 16 else 0)
    return colors


def label(name, length):
    # The English font encodes the male/female Nidoran signs as custom glyphs.
    text = name.upper().replace("\u246e", " F").replace("\u246d", " M")
    if len(text) > length or not re.fullmatch(r"[A-Z0-9 .'-]+", text):
        raise ValueError(f"Unexpected English label {name!r}")
    return '"' + text + '"'


def numbers(seq):
    return ",".join(map(str, seq))


def hard_lab(assets):
    import battlelab
    import trainers
    from ndsrom import Narc

    # Build just the species pools and level bands on a private archive view.
    rom = ArchiveView(assets)
    start = battlelab.add_data(rom, trainers.Names(rom))
    flags, *members = Narc.parse(rom.get_file(trainers.TRPOKE)).files[start:]
    if len(members) != COUNT or len(flags) != COUNT + 1 or flags[0] or set(flags[1:]) != {1, 3, 7}:
        raise ValueError("Missing Hard Battle Lab random pools")
    move_sets, bands = {}, []
    for sp, data in enumerate(members, 1):
        if len(data) != 20 * 24:
            raise ValueError(f"Bad Battle Lab level table for species {sp}")
        for row in struct.iter_unpack("<12H", data):
            moves, items = row[:8], row[8:]
            nonzero = [m for m in moves if m]
            if (not moves[0] or max(moves) >= MOVES or len(set(nonzero)) != len(nonzero)
                    or tuple(nonzero) != moves[:len(nonzero)]
                    or not min(items) or max(items) >= ITEMS):
                raise ValueError(f"Invalid moves or items for species {sp}")
            index = move_sets.setdefault(moves, len(move_sets))
            bands.append(f"{{{index},{{{numbers(items)}}}}}")
    return flags, move_sets, bands


def generate(assets):
    from ndsrom import Narc
    from gen5text import decode_file
    from gamedata import CHART, effectiveness
    from tier1 import DOUBLES_ONLY, UTILITY, WEATHER_ABUSERS

    def archive(path):
        return Narc.parse((assets / "data" / path).read_bytes()).files

    messages = archive("a/0/0/2")
    names = decode_file(messages[70])
    move_names = decode_file(messages[203])
    abilities = decode_file(messages[182])
    weather = [WEATHER_ABUSERS[key] for key in ("rain", "sun", "sand", "hail")]
    utility = set().union(*(group for group, _ in UTILITY.values()))
    personal = archive("a/0/1/6")
    moves = archive("a/0/2/1")
    icons = archive("a/0/0/7")
    colors = palette(icons[0])
    # POKE_TOOL_CalcIconPalette: default form, low nibble of _IconPaletteTable.
    base, = struct.unpack_from("<I", (assets / "header.bin").read_bytes(), 0x28)
    offset = 0x0209E474 - base
    palettes = (assets / "arm9_dec.bin").read_bytes()[offset:offset+COUNT+1]
    flags, move_sets, bands = hard_lab(assets)
    if len(moves) != MOVES or len(move_names) != MOVES or len(bands) != COUNT * 20:
        raise ValueError("Mismatched Battle Lab resources")
    catalog = ['{0,0,0,0,0,{0,0},"RANDOM"}']
    profiles = ["{0}"]
    bitmap = bytearray()
    for sp in range(1, COUNT + 1):
        width, height, packed = icon(icons[sp * 2 + 7])
        types = personal[sp][6:8]
        pal = palettes[sp] & 15
        if pal >= 3 or len(types) != 2 or max(types) >= 17:
            raise ValueError(f"Invalid catalog entry for species {sp}")
        meta = numbers([len(bitmap), width, height, pal, flags[sp]])
        catalog.append(f"{{{meta},{{{numbers(types)}}},{label(names[sp], 10)}}}")
        # Rank a rental using species data only. The ability roll happens
        # in the engine, so only rely on Levitate when it is guaranteed.
        raw = personal[sp]
        possible = {abilities[a] for a in raw[0x18:0x1a] if a}
        chart = [effectiveness(t, types) for t in range(17)]
        if possible == {"Levitate"}:
            chart[4] = 0
        weak = sum(1 << t for t, mult in enumerate(chart) if mult > 16)
        resist = sum(1 << t for t, mult in enumerate(chart) if mult < 16)
        immune = sum(1 << t for t, mult in enumerate(chart) if not mult)
        benefit = sum(1 << i for i, (traits, _) in enumerate(weather) if possible & traits)
        hp, attack, defense, speed, special, sp_def = raw[:6]
        bulk = (2 * hp + defense + sp_def) // 4
        profiles.append("{" + numbers([weak, resist, immune, attack, special, speed, bulk, benefit]) + "}")
        bitmap.extend(packed)
    move_data = ['{0}']
    for i in range(1, MOVES):
        if moves[i][0] >= 17:
            raise ValueError(f"Bad move type for {i}")
        raw, name = moves[i], move_names[i]
        benefit = sum(1 << j for j, (_, attacks) in enumerate(weather) if name in attacks)
        support = 2 if name in DOUBLES_ONLY else int(name in utility)
        meta = numbers([raw[0], raw[2], raw[3], raw[20], benefit, support])
        move_data.append(f"{{{meta},{label(name, 12)}}}")
    coverage = [str(sum(1 << t for t, mult in enumerate(row) if mult > 4)) for row in CHART]
    tables = [
        ("LabSpecies lab_catalog[]", catalog),
        ("LabProfile lab_profiles[]", profiles),
        ("LabMove lab_moves[]", move_data),
        ("uint32_t lab_coverage[]", coverage),
        ("uint32_t lab_palette[]", [hex(v) + "u" for v in colors]),
        ("uint8_t lab_icons[]", [numbers(bitmap[i:i+32]) for i in range(0, len(bitmap), 32)]),
        ("uint16_t lab_move_sets[][8]", ["{" + numbers(m) + "}" for m in move_sets]),
        ("LabBand lab_bands[]", bands),
    ]
    return "".join("static const " + name + " = {\n" + ",\n".join(rows) + "\n};\n"
                   for name, rows in tables)


def patch(root, build):
    header = root / "sdk/ctr_lab_data.h"
    data = generate(build / "assets")
    if not header.exists() or header.read_text() != data:
        header.write_text(data)
    cmake = root / "CMakeLists.txt"
    text = cmake.read_text()
    if CMAKE not in text:
        cmake.write_text(text + CMAKE)
    print(f"Battle Lab: {COUNT} party icons, {MOVES-1} moves, {COUNT*20} level bands")


if __name__ == "__main__":
    patch(Path(sys.argv[1]), Path(sys.argv[2]))
