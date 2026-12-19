"""Tier 1: data-only difficulty for trainer battles.

- AI flags: every trainer gets the full single-battle script set (+ doubles strategy when needed)
- IVs: floor for regular trainers that grows with level; 31 IVs for bosses
- Movesets: generated from the level-up learnset (plus any vanilla custom moves) by a
  scoring model instead of "last four moves learned"
- Held items and bosses' bag items on a difficulty curve by game stage, drawn at random (seeded per
  trainer) from role-aware pools: see trainer_items.py
"""
from gamedata import (GameData, TYPES, effectiveness, NORMAL, FIGHTING, GHOST, DRAGON)
from trainers import Names

BOSS_CLASSES = {'Leader', 'Elite Four', 'Champion'}
BOSS_NAMES = {'N', 'Ghetsis', 'Cheren', 'Bianca', 'Alder', 'Cynthia', 'Colress'}

# AI flag masks (re/tier2/small.md section 12). Bits: 0x1 Basic, 0x2 EvalAttack, 0x4 Expert,
# 0x8 SetupFirstTurn, 0x80 doubles TagStrategy, 0x100 CheckHP, 0x200 Weather, 0x400 Harassment.
# Masks are ASSIGNED: vanilla 0x10 (first-rival "mercy" script) and 0x20 (N's cinematic Fusion
# bonus) are dropped on purpose; 0x40/0x800/0x1000/0x2000 are never used (harmful/broken).
AI_BASE = 0x107
AI_DOUBLES = 0x80          # every trainer: two single-battle trainers can team up into a double
AI_HARD = 0x008 | 0x400    # only valid with the Tier 2 patched scripts 3 and 10
AI_WEATHER = 0x200         # only valid with the Tier 2 fix of script 9
WEATHER_MOVES = {'Rain Dance': 'rain', 'Sunny Day': 'sun', 'Sandstorm': 'sand', 'Hail': 'hail'}
WEATHER_ABUSERS = {
    'rain': ({'Swift Swim', 'Rain Dish', 'Dry Skin', 'Hydration'}, {'Thunder', 'Hurricane'}),
    'sun': ({'Chlorophyll', 'Solar Power', 'Leaf Guard', 'Flower Gift'}, {'SolarBeam'}),
    'sand': ({'Sand Veil', 'Sand Rush', 'Sand Force'}, set()),
    'hail': ({'Ice Body', 'Snow Cloak'}, {'Blizzard'}),
}

RECHARGE = {'Hyper Beam', 'Giga Impact', 'Blast Burn', 'Hydro Cannon', 'Frenzy Plant',
            'Rock Wrecker', 'Roar of Time'}
SELF_KO = {'Selfdestruct', 'Explosion', 'Final Gambit'}
TWO_TURN = {'SolarBeam', 'Sky Attack', 'Razor Wind', 'Skull Bash', 'Dig', 'Fly', 'Bounce',
            'Dive', 'Shadow Force', 'Freeze Shock', 'Ice Burn', 'Sky Drop'}
SITUATIONAL = {'Dream Eater': 0.1, 'Focus Punch': 0.3, 'Last Resort': 0.3, 'Synchronoise': 0.3,
               'Snore': 0.05, 'Fake Out': 0.5, 'Future Sight': 0.6, 'Doom Desire': 0.6,
               'Rollout': 0.4, 'Ice Ball': 0.4, 'Uproar': 0.5, 'Bide': 0.1, 'Counter': 0.3,
               'Mirror Coat': 0.3, 'Metal Burst': 0.3, 'Endeavor': 0.3, 'Flail': 0.4,
               'Reversal': 0.4, 'Present': 0.3, 'Punishment': 0.5, 'Spit Up': 0.1,
               'Natural Gift': 0.2, 'Fling': 0.2, 'Belch': 0.1, 'Stored Power': 0.4,
               'Acrobatics': 0.9, 'Retaliate': 0.8, 'Echoed Voice': 0.8, 'Round': 0.9,
               'Thrash': 0.9, 'Outrage': 0.9, 'Petal Dance': 0.9, 'Self-Destruct': 0.3,
               'Struggle': 0.0, 'Overheat': 0.85, 'Leaf Storm': 0.85, 'Draco Meteor': 0.85,
               'Psycho Boost': 0.85, 'Close Combat': 0.9, 'Superpower': 0.85, 'V-create': 0.9,
               'Hi Jump Kick': 0.85, 'Jump Kick': 0.85, 'Steel Wing': 1.0}
FIXED_POWER = {'Seismic Toss': 'level', 'Night Shade': 'level', 'Psywave': 'level',
               'Dragon Rage': 40, 'SonicBoom': 20, 'Super Fang': 50, 'Low Kick': 60,
               'Grass Knot': 60, 'Return': 80, 'Frustration': 30, 'Gyro Ball': 60,
               'Electro Ball': 60, 'Magnitude': 70, 'Trump Card': 50, 'Wring Out': 60,
               'Crush Grip': 60, 'Heat Crash': 60, 'Heavy Slam': 60, 'Hidden Power': 60,
               'Beat Up': 30, 'Hex': 55, 'Payback': 60, 'Avalanche': 70, 'Revenge': 70,
               'Weather Ball': 60, 'Pursuit': 45, 'Facade': 70, 'Brine': 65, 'Assurance': 60,
               'Fury Cutter': 30, 'Rage': 20, 'Triple Kick': 30, 'Water Spout': 120,
               'Eruption': 120, 'Smelling Salts': 60, 'Wake-Up Slap': 60}
# utility moves: value comparable to the damaging-move score scale (~ effective power)
UTILITY = {
    'setup': ({'Swords Dance', 'Nasty Plot', 'Calm Mind', 'Dragon Dance', 'Quiver Dance',
               'Bulk Up', 'Coil', 'Shell Smash', 'Shift Gear', 'Tail Glow', 'Hone Claws',
               'Curse', 'Growth', 'Work Up', 'Agility', 'Rock Polish', 'Autotomize',
               'Belly Drum', 'Iron Defense', 'Acid Armor', 'Amnesia', 'Cosmic Power',
               'Barrier', 'Cotton Guard'}, 75),
    'status': ({'Will-O-Wisp', 'Thunder Wave', 'Toxic', 'Spore', 'Sleep Powder', 'Hypnosis',
                'Lovely Kiss', 'Glare', 'Stun Spore', 'Yawn', 'Dark Void', 'Confuse Ray',
                'Leech Seed', 'Sing', 'GrassWhistle', 'PoisonPowder', 'Poison Gas',
                'Swagger', 'Supersonic'}, 65),
    'recovery': ({'Recover', 'Roost', 'Slack Off', 'Softboiled', 'Milk Drink', 'Synthesis',
                  'Moonlight', 'Morning Sun', 'Heal Order', 'Wish'}, 60),
    'field': ({'Stealth Rock', 'Spikes', 'Toxic Spikes', 'Reflect', 'Light Screen', 'Taunt',
               'Encore', 'Substitute', 'Protect', 'Detect', 'Haze', 'Trick Room',
               'Tailwind', 'Rain Dance', 'Sunny Day', 'Sandstorm', 'Hail'}, 45),
}
DOUBLES_ONLY = {'Helping Hand', 'Follow Me', 'Rage Powder', 'Ally Switch', 'Wide Guard',
                'Quick Guard', 'After You', 'Quash', 'Aromatherapy', 'Heal Pulse'}
WEAK_SETUP = {'Work Up': 0.7, 'Growth': 0.7, 'Hone Claws': 0.8, 'Iron Defense': 0.6,
              'Acid Armor': 0.6, 'Amnesia': 0.6, 'Cosmic Power': 0.6, 'Barrier': 0.6,
              'Cotton Guard': 0.6, 'Belly Drum': 0.7, 'Agility': 0.7, 'Rock Polish': 0.7,
              'Autotomize': 0.7, 'Curse': 0.8}
LOW_ACC_STATUS = {'Sing': 0.55, 'GrassWhistle': 0.55, 'Supersonic': 0.4, 'Hypnosis': 0.75,
                  'PoisonPowder': 0.6, 'Poison Gas': 0.7, 'Swagger': 0.5, 'Lovely Kiss': 0.8,
                  'Dark Void': 0.9}


class MovesetBuilder:
    def __init__(self, data: GameData, names: Names):
        self.g = data
        self.n = names
        self.utility = {}
        for kind, (moves, value) in UTILITY.items():
            for m in moves:
                try:
                    self.utility[Names.lookup(names.moves, m)] = (kind, value * WEAK_SETUP.get(m, 1.0)
                                                                 * LOW_ACC_STATUS.get(m, 1.0))
                except KeyError:
                    pass

    def damage_score(self, mv, sp, level):
        name = self.n.moves[mv]
        m = self.g.moves[mv]
        if not m.damaging and name not in FIXED_POWER:
            return 0.0
        power = FIXED_POWER.get(name, m.power)
        if power == 'level':
            power = level
        acc = 1.0 if m.accuracy > 100 else m.accuracy / 100.0
        hits = 1.0
        if m.hit_max > 1:
            hits = m.hit_max if m.hit_min == m.hit_max else 3.0
        stab = 1.5 if m.type in sp.types and name not in FIXED_POWER else 1.0
        if name in ('Seismic Toss', 'Night Shade', 'Dragon Rage', 'SonicBoom', 'Super Fang'):
            stat = 1.0
        else:
            best = max(sp.atk, sp.spa, 1)
            stat = (sp.atk if m.category == 1 else sp.spa) / best
            stat = stat ** 1.5
        score = power * acc * hits * stab * stat
        if name in RECHARGE:
            score *= 0.35
        if name in SELF_KO:
            score *= 0.25
        if name in TWO_TURN:
            score *= 0.5
        score *= SITUATIONAL.get(name, 1.0)
        if m.priority > 0:
            score *= 1.15
        if m.recoil < 0:
            score *= 0.95
        return score

    def coverage_gain(self, mtype, chosen_types):
        gain = 0
        for d in range(17):
            if effectiveness(mtype, (d,)) > 16 and not any(effectiveness(t, (d,)) > 16 for t in chosen_types):
                gain += 1
        return gain

    def build(self, species, level, extra=(), boss=False, doubles=False):
        sp = self.g.species[species]
        cands = list(dict.fromkeys(list(extra) + self.g.level_moves(species, level)))
        cands = [m for m in cands if 0 < m < len(self.g.moves)
                 and (doubles or self.n.moves[m] not in DOUBLES_ONLY)]
        dmg = {m: self.damage_score(m, sp, level) for m in cands}
        # moves Game Freak hand-picked (TMs, tutor, egg) get a bonus so good designs survive
        for m in extra:
            if m in dmg:
                dmg[m] *= 1.2
        vanilla_util = {m for m in extra if m in self.utility}
        chosen, ctypes = [], []

        def take(m):
            chosen.append(m)
            if dmg.get(m, 0) > 0:
                ctypes.append(self.g.moves[m].type)

        # 1. best STAB per type
        for t in sp.types:
            stab = [m for m in cands if dmg[m] > 0 and self.g.moves[m].type == t and m not in chosen]
            if stab:
                take(max(stab, key=lambda m: dmg[m]))
        # 2. coverage
        for _ in range(2):
            if len(chosen) >= 3:
                break
            cov = [(self.coverage_gain(self.g.moves[m].type, ctypes) * 0.12 + 0.6) * dmg[m]
                   for m in cands if dmg[m] > 0 and m not in chosen and self.g.moves[m].type not in ctypes]
            opts = [m for m in cands if dmg[m] > 0 and m not in chosen and self.g.moves[m].type not in ctypes]
            if not opts:
                break
            best = max(zip(cov, opts))
            if best[0] < 25:
                break
            take(best[1])
        # 3. one utility move (two for bosses: setup/status + recovery)
        util = [(v[1] * (1.25 if m in vanilla_util else 1.0), m)
                for m, v in self.utility.items() if m in cands and m not in chosen]
        util.sort(reverse=True)
        kinds = set()
        for val, m in util:
            if len(chosen) >= 4 or len(kinds) >= (2 if boss else 1):
                break
            kind = self.utility[m][0]
            if kind in kinds:
                continue
            # a utility move must beat the damaging option we'd otherwise add in its place
            remaining = sorted((dmg[x] * (0.45 if self.g.moves[x].type in ctypes else 1.0)
                                for x in cands if dmg[x] > 0 and x not in chosen), reverse=True)
            if remaining and len(chosen) + 1 >= 4 and remaining[0] > val * 1.6:
                continue
            take(m)
            kinds.add(kind)
        # 4. fill with best remaining damaging moves, then anything
        rest = sorted((m for m in cands if m not in chosen and dmg[m] > 0),
                      key=lambda m: dmg[m] * (0.45 if self.g.moves[m].type in ctypes else 1.0), reverse=True)
        for m in rest:
            if len(chosen) >= 4:
                break
            take(m)
        for m in reversed(cands):
            if len(chosen) >= 4:
                break
            if m not in chosen:
                take(m)
        return (chosen + [0, 0, 0, 0])[:4]


def item_id(names, name):
    return Names.lookup(names.items, name)


TYPE_BOOST = {'Normal': 'Silk Scarf', 'Fighting': 'Black Belt', 'Flying': 'Sharp Beak',
              'Poison': 'Poison Barb', 'Ground': 'Soft Sand', 'Rock': 'Hard Stone',
              'Bug': 'SilverPowder', 'Ghost': 'Spell Tag', 'Steel': 'Metal Coat', 'Fire': 'Charcoal',
              'Water': 'Mystic Water', 'Grass': 'Miracle Seed', 'Electric': 'Magnet',
              'Psychic': 'TwistedSpoon', 'Ice': 'NeverMeltIce', 'Dragon': 'Dragon Fang',
              'Dark': 'BlackGlasses'}


def is_boss(t, names):
    return names.classes[t['class']] in BOSS_CLASSES or names.trainers[t['id']] in BOSS_NAMES


def weather_team(t, names, g):
    kinds = set()
    for m in t['party']:
        for mv in m.get('moves') or []:
            k = WEATHER_MOVES.get(names.moves[mv])
            if k:
                kinds.add(k)
    for k in kinds:
        abil, moves = WEATHER_ABUSERS[k]
        for m in t['party']:
            sp = g.species[m['species']]
            if any(names.abilities[a] in abil for a in sp.abilities if a):
                return True
            if any(names.moves[x] in moves or names.moves[x] == 'Weather Ball' for x in (m.get('moves') or [])):
                return True
    return False


def ai_mask(t, vanilla_ai, boss, tier2, names, g):
    m = AI_BASE | AI_DOUBLES
    if tier2 and (boss or t['battle_type'] in (1, 2, 3) or (vanilla_ai & 0x80)):
        m |= AI_HARD
    if tier2 and weather_team(t, names, g):
        m |= AI_WEATHER
    return m


def apply(rom, trainers, log=None, tier2=False, item_seed=None):
    from trainer_items import ItemAssigner, SEED
    names = Names(rom)
    g = GameData(rom)
    mb = MovesetBuilder(g, names)
    items = ItemAssigner(rom, g, names, SEED if item_seed is None else item_seed)
    changes = 0
    for t in trainers:
        if 'raw' in t or not t['party']:
            continue
        boss = is_boss(t, names)
        multi = t['battle_type'] in (1, 2, 3)
        vanilla_ai = t['ai']
        for i, m in enumerate(t['party']):
            lv = m['level']
            # IVs
            if boss:
                m['difficulty'] = 255
            else:
                floor_iv = min(31, 8 + lv // 3)
                m['difficulty'] = max(m['difficulty'], (floor_iv * 255 + 30) // 31)
            # moves
            extra = [x for x in (m.get('moves') or []) if x]
            m['moves'] = mb.build(m['species'], lv, extra=extra, boss=boss, doubles=multi)
        # held items and boss bag items: difficulty curve by game stage (trainer_items.py)
        items.assign(t, boss)
        t['ai'] = ai_mask(t, vanilla_ai, boss, tier2, names, g)
        changes += 1
        if log is not None:
            log.append(t['id'])
    return changes
