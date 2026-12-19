"""Pokemon Black game data: species (personal), level-up learnsets, moves, Gen 5 type chart."""
import struct

from ndsrom import Narc

PERSONAL = 'a/0/1/6'
LEARNSET = 'a/0/1/8'
MOVES = 'a/0/2/1'

TYPES = ['Normal', 'Fighting', 'Flying', 'Poison', 'Ground', 'Rock', 'Bug', 'Ghost', 'Steel',
         'Fire', 'Water', 'Grass', 'Electric', 'Psychic', 'Ice', 'Dragon', 'Dark']
(NORMAL, FIGHTING, FLYING, POISON, GROUND, ROCK, BUG, GHOST, STEEL, FIRE, WATER, GRASS,
 ELECTRIC, PSYCHIC, ICE, DRAGON, DARK) = range(17)

# Gen 5 type chart: CHART[atk][def] in quarter units (0 = immune, 2 = 0.5x, 4 = 1x, 8 = 2x)
_SE = {
    FIGHTING: [NORMAL, ROCK, STEEL, ICE, DARK], FLYING: [FIGHTING, BUG, GRASS],
    POISON: [GRASS], GROUND: [POISON, ROCK, STEEL, FIRE, ELECTRIC], ROCK: [FLYING, BUG, FIRE, ICE],
    BUG: [GRASS, PSYCHIC, DARK], GHOST: [GHOST, PSYCHIC], STEEL: [ROCK, ICE],
    FIRE: [BUG, STEEL, GRASS, ICE], WATER: [GROUND, ROCK, FIRE], GRASS: [GROUND, ROCK, WATER],
    ELECTRIC: [FLYING, WATER], PSYCHIC: [FIGHTING, POISON], ICE: [FLYING, GROUND, GRASS, DRAGON],
    DRAGON: [DRAGON], DARK: [GHOST, PSYCHIC],
}
_NVE = {
    NORMAL: [ROCK, STEEL], FIGHTING: [FLYING, POISON, BUG, PSYCHIC], FLYING: [ROCK, STEEL, ELECTRIC],
    POISON: [POISON, GROUND, ROCK, GHOST], GROUND: [BUG, GRASS], ROCK: [FIGHTING, GROUND, STEEL],
    BUG: [FIGHTING, FLYING, POISON, GHOST, STEEL, FIRE], GHOST: [DARK, STEEL],
    STEEL: [STEEL, FIRE, WATER, ELECTRIC], FIRE: [ROCK, FIRE, WATER, DRAGON],
    WATER: [WATER, GRASS, DRAGON], GRASS: [FLYING, POISON, BUG, STEEL, FIRE, GRASS, DRAGON],
    ELECTRIC: [GRASS, ELECTRIC, DRAGON], PSYCHIC: [STEEL, PSYCHIC], ICE: [STEEL, FIRE, WATER, ICE],
    DRAGON: [STEEL], DARK: [FIGHTING, DARK, STEEL],
}
_IMM = {NORMAL: [GHOST], FIGHTING: [GHOST], POISON: [STEEL], GROUND: [FLYING], GHOST: [NORMAL],
        ELECTRIC: [GROUND], PSYCHIC: [DARK]}
CHART = [[4] * 17 for _ in range(17)]
for a, ds in _SE.items():
    for d in ds:
        CHART[a][d] = 8
for a, ds in _NVE.items():
    for d in ds:
        CHART[a][d] = 2
for a, ds in _IMM.items():
    for d in ds:
        CHART[a][d] = 0


def effectiveness(atk_type, def_types):
    """Return multiplier * 16 (16 = neutral)."""
    m = 16
    for i, d in enumerate(dict.fromkeys(def_types)):
        m = m * CHART[atk_type][d] // 4
    return m


class Species:
    def __init__(self, idx, raw):
        self.idx = idx
        self.raw = raw
        (self.hp, self.atk, self.df, self.spe, self.spa, self.spd,
         self.type1, self.type2) = raw[:8]
        self.abilities = (raw[0x18], raw[0x19], raw[0x1A]) if len(raw) > 0x1A else (0, 0, 0)
        self.form_stats_idx = struct.unpack_from('<H', raw, 0x1C)[0] if len(raw) > 0x1D else 0
        self.form_count = raw[0x20] if len(raw) > 0x20 else 0

    @property
    def types(self):
        return (self.type1, self.type2) if self.type1 != self.type2 else (self.type1,)


class Move:
    def __init__(self, idx, raw):
        self.idx = idx
        self.raw = raw
        self.type, self.quality, self.category, self.power, self.accuracy, self.pp = raw[:6]
        self.priority = struct.unpack_from('<b', raw, 6)[0]
        self.hit_min, self.hit_max = raw[7] & 0xF, raw[7] >> 4
        self.inflict = struct.unpack_from('<H', raw, 8)[0]
        self.inflict_chance = raw[10]
        self.crit_stage = raw[14]
        self.flinch = raw[15]
        self.effect = struct.unpack_from('<H', raw, 16)[0]
        self.recoil = struct.unpack_from('<b', raw, 18)[0]
        self.heal = struct.unpack_from('<b', raw, 19)[0]
        self.target = raw[20]
        self.stats = list(raw[21:24])
        self.stages = list(struct.unpack_from('<3b', raw, 24))
        self.stat_chance = list(raw[27:30])
        self.flags = struct.unpack_from('<I', raw, 32)[0]

    @property
    def damaging(self):
        return self.category in (1, 2) and self.power > 1


class GameData:
    def __init__(self, rom):
        self.species = [Species(i, f) for i, f in enumerate(Narc.parse(rom.get_file(PERSONAL)).files)]
        self.moves = [Move(i, f) for i, f in enumerate(Narc.parse(rom.get_file(MOVES)).files)]
        self.learnsets = []
        for f in Narc.parse(rom.get_file(LEARNSET)).files:
            ls = []
            for o in range(0, len(f) - 3, 4):
                mv, lv = struct.unpack_from('<HH', f, o)
                if mv == 0xFFFF:
                    break
                ls.append((lv, mv))
            self.learnsets.append(ls)

    def level_moves(self, species, level):
        """Moves learnable by level-up at or below level, deduplicated, in learn order."""
        seen = []
        for lv, mv in self.learnsets[species]:
            if lv <= level and mv not in seen:
                seen.append(mv)
        return seen

    def default_moveset(self, species, level):
        """What the game gives a trainer mon without custom moves: last 4 level-up moves."""
        return self.level_moves(species, level)[-4:]
