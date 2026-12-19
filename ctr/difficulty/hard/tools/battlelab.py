"""Build only the species and level pools used by the 3DS Battle Lab."""
import random
import struct
import trainers
from gamedata import GameData
from ndsrom import Narc
from tier1 import MovesetBuilder
from trainer_items import MonInfo, held_pool, load_nfe, stage_of

NUM_SPECIES = 649
BANDS = 20
POOL_MOVES = 8
LEVELS = range(5, 101, 5)
LEGENDARY = {
    'Articuno', 'Zapdos', 'Moltres', 'Mewtwo', 'Mew', 'Raikou', 'Entei', 'Suicune', 'Lugia', 'Ho-Oh',
    'Celebi', 'Regirock', 'Regice', 'Registeel', 'Latias', 'Latios', 'Kyogre', 'Groudon', 'Rayquaza',
    'Jirachi', 'Deoxys', 'Uxie', 'Mesprit', 'Azelf', 'Dialga', 'Palkia', 'Heatran', 'Regigigas',
    'Giratina', 'Cresselia', 'Phione', 'Manaphy', 'Darkrai', 'Shaymin', 'Arceus', 'Victini', 'Cobalion',
    'Terrakion', 'Virizion', 'Tornadus', 'Thundurus', 'Reshiram', 'Zekrom', 'Landorus', 'Kyurem',
    'Keldeo', 'Meloetta', 'Genesect'}


def species_flags(g, names, nfe):
    flags = bytearray(NUM_SPECIES + 1)
    for s in range(1, NUM_SPECIES + 1):
        flags[s] = 1 | (0 if s in nfe else 2) | (4 if names.species[s] in LEGENDARY else 0)
    return bytes(flags)


def species_member(sp, mb, g, names, nfe, rnd):
    """20 bands x (8 moves, 4 items) u16."""
    out = bytearray()
    for b in range(BANDS):
        lv = LEVELS[b]
        best = [m for m in mb.build(sp, lv, doubles=True) if m]
        cands = list(dict.fromkeys(g.level_moves(sp, lv)))
        info = g.species[sp]
        score = {m: mb.damage_score(m, info, lv) + (30 * mb.utility[m][1] if m in mb.utility else 0)
                 for m in cands}
        runners = sorted((m for m in cands if m not in best), key=lambda m: -score[m])
        pool = list(dict.fromkeys(best + runners))[:POOL_MOVES]
        pool += [0] * (POOL_MOVES - len(pool))
        mi = MonInfo({'species': sp, 'level': lv, 'moves': best}, g, names, sp in nfe)
        weights = held_pool(mi, max(1, stage_of(lv)))
        items = []
        for _ in range(4):
            name = None
            for _try in range(10):
                name = _pick(rnd, weights)
                if name and name not in items:
                    break
            items.append(name)
        ids = [Names_lookup(names, n) for n in items]
        out += struct.pack('<8H4H', *pool, *ids)
    return bytes(out)


def _pick(rnd, pool):
    items = [(k, w) for k, w in pool.items() if k and w > 0]
    total = sum(w for _, w in items)
    if total <= 0:
        return None
    r = rnd.random() * total
    for k, w in items:
        r -= w
        if r < 0:
            return k
    return items[-1][0]


def Names_lookup(names, name):
    if not name:
        return 0
    try:
        return trainers.Names.lookup(names.items, name)
    except KeyError:
        return 0


def add_data(rom, names):
    g = GameData(rom)
    mb = MovesetBuilder(g, names)
    nfe = load_nfe(rom)
    rnd = random.Random(0xBA77)
    pk = Narc.parse(rom.get_file(trainers.TRPOKE))
    base = len(pk.files)
    pk.files.append(species_flags(g, names, nfe))
    for sp in range(1, NUM_SPECIES + 1):
        pk.files.append(species_member(sp, mb, g, names, nfe, rnd))
    rom.set_file(trainers.TRPOKE, pk.build())
    return base              # member base = species flags, member base + species = that species
