"""Choose held items and trainer supplies for the current difficulty."""
import random
import struct

from gamedata import TYPES, effectiveness
from ndsrom import Narc
from trainers import Names

SEED = 0x5EED17E5

STAGE_LEVELS = (10, 20, 30, 40, 50)   # stage 0 below 10 ... stage 5 at 50+


def stage_of(max_lv):
    return sum(max_lv >= x for x in STAGE_LEVELS)


FINAL_CLASSES = {'Elite Four', 'Champion'}
FINAL_NAMES = {'Ghetsis', 'Cynthia', 'Alder'}

# chance a mon gets a (new) held item: (ace, others) per stage
HELD_CHANCE_BOSS = [(0.35, 0.0), (0.6, 0.15), (0.85, 0.35), (1.0, 0.6), (1.0, 0.85), (1.0, 1.0)]
HELD_CHANCE_REGULAR = [(0.0, 0.0), (0.12, 0.0), (0.25, 0.03), (0.35, 0.08), (0.45, 0.12), (0.6, 0.2)]

# boss bag items: (min, max) count per stage; final bosses (E4, Champion, Ghetsis...) get +1
BAG_COUNT = [(0, 0), (0, 1), (1, 2), (2, 2), (2, 3), (3, 4)]
BAG_HEALS = [
    {'Potion': 1},
    {'Potion': 3, 'Super Potion': 1},
    {'Super Potion': 3, 'Potion': 1, 'Hyper Potion': 1},
    {'Hyper Potion': 3, 'Super Potion': 2, 'Full Restore': 1},
    {'Hyper Potion': 2, 'Full Restore': 2, 'Max Potion': 1},
    {'Full Restore': 4, 'Max Potion': 2, 'Hyper Potion': 1},
]
BAG_CAPS = {'Max Potion': 1}                    # per trainer
FULL_RESTORE_CAP = [0, 0, 0, 1, 2, 2]           # per stage; final bosses +1
STATUS_CURES = ['Parlyz Heal', 'Antidote', 'Burn Heal', 'Awakening', 'Ice Heal']
# (kind, weight): what a bag slot holds; the trainer item AI uses heals at <= 1/3 HP, cures on
# the matching status and X items / Dire Hit right away (re/battle_client_ai.md section 6)
BAG_KINDS = [('heal', 55), ('x', 25), ('cure', 20)]

TYPE_BOOST = {'Normal': 'Silk Scarf', 'Fighting': 'Black Belt', 'Flying': 'Sharp Beak',
              'Poison': 'Poison Barb', 'Ground': 'Soft Sand', 'Rock': 'Hard Stone',
              'Bug': 'SilverPowder', 'Ghost': 'Spell Tag', 'Steel': 'Metal Coat', 'Fire': 'Charcoal',
              'Water': 'Mystic Water', 'Grass': 'Miracle Seed', 'Electric': 'Magnet',
              'Psychic': 'TwistedSpoon', 'Ice': 'NeverMeltIce', 'Dragon': 'Dragon Fang',
              'Dark': 'BlackGlasses'}
RESIST_BERRY = {'Fire': 'Occa Berry', 'Water': 'Passho Berry', 'Electric': 'Wacan Berry',
                'Grass': 'Rindo Berry', 'Ice': 'Yache Berry', 'Fighting': 'Chople Berry',
                'Poison': 'Kebia Berry', 'Ground': 'Shuca Berry', 'Flying': 'Coba Berry',
                'Psychic': 'Payapa Berry', 'Bug': 'Tanga Berry', 'Rock': 'Charti Berry',
                'Ghost': 'Kasib Berry', 'Dragon': 'Haban Berry', 'Dark': 'Colbur Berry',
                'Steel': 'Babiri Berry'}
STATUS_BERRIES = ['Cheri Berry', 'Chesto Berry', 'Pecha Berry', 'Rawst Berry', 'Aspear Berry',
                  'Persim Berry']
WEATHER_ROCK = {'Rain Dance': 'Damp Rock', 'Sunny Day': 'Heat Rock', 'Sandstorm': 'Smooth Rock',
                'Hail': 'Icy Rock'}
TWO_TURN = {'SolarBeam', 'Sky Attack', 'Razor Wind', 'Skull Bash', 'Freeze Shock', 'Ice Burn',
            'Bounce', 'Fly', 'Dig', 'Dive', 'Shadow Force'}
SELF_DROP = {'Overheat', 'Leaf Storm', 'Draco Meteor', 'Psycho Boost', 'Close Combat', 'Superpower',
             'V-create', 'Shell Smash', 'Hammer Arm'}
HIGH_CRIT = {'Slash', 'Night Slash', 'Stone Edge', 'Cross Chop', 'Leaf Blade', 'Psycho Cut',
             'Shadow Claw', 'Air Cutter', 'Crabhammer', 'Karate Chop', 'Razor Leaf', 'Attack Order',
             'Spacial Rend', 'Blaze Kick', 'Cross Poison', 'Poison Tail', 'Drill Run', 'Aeroblast'}


class MonInfo:
    """what the item picker needs to know about one party member"""

    def __init__(self, m, g, names, nfe):
        sp = g.species[m['species']]
        self.sp = sp
        self.types = sp.types
        self.level = m['level']
        self.moves = [x for x in (m.get('moves') or []) if x]
        self.move_names = {names.moves[x] for x in self.moves}
        dmg = [x for x in self.moves if g.moves[x].damaging]
        self.all_attacks = len(self.moves) == 4 and len(dmg) == 4
        self.attack_types = {g.moves[x].type for x in dmg}
        stab = [g.moves[x].type for x in dmg if g.moves[x].type in sp.types]
        self.main_type = TYPES[stab[0] if stab else sp.type1]
        self.physical = sp.atk >= sp.spa
        self.offense = max(sp.atk, sp.spa)
        self.bulk = sp.hp + sp.df + sp.spd
        self.speed = sp.spe
        self.nfe = nfe
        weak = [(effectiveness(t, sp.types), t) for t in range(17)]
        weak = [w for w in weak if w[0] > 16]
        self.weakness = TYPES[max(weak)[1]] if weak else None
        regular = [a for a in sp.abilities[:2] if a]   # trainers never get the hidden ability
        self.levitates = bool(regular) and all(names.abilities[a] == 'Levitate' for a in regular)
        self.ground_weak = effectiveness(TYPES.index('Ground'), sp.types) > 16 and not self.levitates


def held_pool(mi, stage):
    """weighted candidate held items for one mon at a (pool) stage"""
    p = {}

    def add(item, w, ok=True):
        if ok and w > 0:
            p[item] = p.get(item, 0) + w

    # early game: small berries only
    add('Oran Berry', [4, 3, 1.5, 0.3, 0, 0][stage])
    for b in STATUS_BERRIES:
        add(b, [0.6, 0.6, 0.4, 0.2, 0.1, 0][stage])
    if stage >= 1:
        add(TYPE_BOOST[mi.main_type], [0, 2.5, 2, 1.2, 0.8, 0.5][stage])
        add('Quick Claw', 0.8, mi.speed < 60)
    if stage >= 2:
        add('Sitrus Berry', [0, 0, 3, 2.5, 2, 1.5][stage])
        add(mi.main_type + ' Gem', 1.2)
        add('Muscle Band' if mi.physical else 'Wise Glasses', 1.0)
        add('Scope Lens', 1.2 if mi.move_names & HIGH_CRIT else 0.4)
        add('Shell Bell', 0.4)
        add('Power Herb', 3, bool(mi.move_names & TWO_TURN))
        add('Light Clay', 2, bool(mi.move_names & {'Reflect', 'Light Screen'}))
        for mv, rock in WEATHER_ROCK.items():
            add(rock, 2, mv in mi.move_names)
    if stage >= 3:
        add('Lum Berry', 2)
        add(RESIST_BERRY.get(mi.weakness, ''), 1.5, mi.weakness in RESIST_BERRY)
        add('Liechi Berry' if mi.physical else 'Petaya Berry', 0.8)
        add('Salac Berry', 0.6, mi.speed >= 70)
        add('Ganlon Berry' if mi.physical else 'Apicot Berry', 0.3, mi.bulk >= 240)
        poison = TYPES.index('Poison') in mi.types
        add('Black Sludge' if poison else 'Leftovers', 2.5 if mi.bulk >= 240 else 1.2)
        add('Eviolite', 3, mi.nfe)
        add('Air Balloon', 1.5, mi.ground_weak)
        add('Expert Belt', 1.5, len(mi.attack_types) >= 3)
        add('Focus Sash', 1.5, mi.bulk < 210)
        add('White Herb', 1.0, bool(mi.move_names & SELF_DROP))
        add('BrightPowder', 0.4)
        add("King's Rock", 0.4, mi.speed >= 90)
    if stage >= 4:
        add('Life Orb', 2, mi.offense >= 90)
        add('Rocky Helmet', 1, mi.sp.hp + mi.sp.df >= 170)
        add('Choice Band' if mi.physical else 'Choice Specs', 1.2, mi.all_attacks and mi.offense >= 95)
        add('Choice Scarf', 1.0, mi.all_attacks and 60 <= mi.speed <= 100)
        add('Razor Claw', 0.8, bool(mi.move_names & HIGH_CRIT))
        add('Mental Herb', 0.3)
    return p


def pick(rnd, pool, exclude=()):
    items = [(k, w) for k, w in pool.items() if k not in exclude and k]
    total = sum(w for _, w in items)
    if total <= 0:
        return None
    r = rnd.random() * total
    for k, w in items:
        r -= w
        if r < 0:
            return k
    return items[-1][0]


def x_item(rnd, physical_share):
    pool = {'X Attack': 3 * physical_share, 'X Special': 3 * (1 - physical_share), 'X Speed': 2.5,
            'X Defend': 0.8, 'X Sp. Def': 0.8, 'X Accuracy': 0.4, 'Dire Hit': 0.8}
    return pick(rnd, pool)


def load_nfe(rom):
    """species that can still evolve (evolution table a/0/1/9: 7 x {method, param, target})"""
    nfe = set()
    for sp, raw in enumerate(Narc.parse(rom.get_file('a/0/1/9')).files):
        if any(struct.unpack_from('<3H', raw, 6 * i)[2] for i in range(len(raw) // 6)):
            nfe.add(sp)
    return nfe


class ItemAssigner:
    def __init__(self, rom, g, names, seed=SEED):
        self.g, self.n, self.seed = g, names, seed
        self.nfe = load_nfe(rom)

    def id(self, name):
        return Names.lookup(self.n.items, name)

    def assign(self, t, boss):
        """fill empty held-item slots and (bosses) the bag for one trainer, in place"""
        n = self.n
        party = t['party']
        rnd = random.Random(self.seed * 1000003 + t['id'])
        max_lv = max(m['level'] for m in party)
        stage = stage_of(max_lv)
        final = boss and (n.classes[t['class']] in FINAL_CLASSES or n.trainers[t['id']] in FINAL_NAMES
                          or (n.trainers[t['id']] == 'N' and stage >= 5))
        ace = max(range(len(party)), key=lambda i: (party[i]['level'], i))
        chance = (HELD_CHANCE_BOSS if boss else HELD_CHANCE_REGULAR)[stage]
        pool_stage = stage if boss else max(0, stage - 1)
        used = {n.items[m['item']] for m in party if m.get('item')}
        infos = [MonInfo(m, self.g, n, m['species'] in self.nfe) for m in party]
        order = [ace] + [i for i in range(len(party)) if i != ace]
        if stage == 0 and used:
            order = []   # opening battles: one small item per team at most, vanilla's included
        for i in order:
            m = party[i]
            if m.get('item'):
                continue
            if rnd.random() >= chance[0 if i == ace else 1]:
                continue
            item = pick(rnd, held_pool(infos[i], pool_stage), used)
            if item:
                m['item'] = self.id(item)
                used.add(item)
        if boss:
            lo, hi = BAG_COUNT[stage]
            count = rnd.randint(lo, hi) + (1 if final and stage >= 2 else 0)
            count = min(count, 4)
            caps = dict(BAG_CAPS, **{'Full Restore': FULL_RESTORE_CAP[stage] + (1 if final else 0)})
            phys = sum(1 for x in infos if x.physical) / len(infos)
            bag = []
            # from mid game a boss always carries at least one heal, in slot 0 (it opens first, N3)
            sure_heal = stage >= 3 or (stage == 2 and rnd.random() < 0.6)
            for k in range(count):
                for _try in range(8):
                    kind = 'heal' if k == 0 and sure_heal else pick(rnd, dict(BAG_KINDS))
                    if kind == 'heal':
                        it = pick(rnd, BAG_HEALS[stage])
                    elif kind == 'x':
                        it = x_item(rnd, phys)
                    else:
                        it = 'Full Heal' if stage >= 2 and rnd.random() < 0.6 else rnd.choice(STATUS_CURES)
                    if bag.count(it) < caps.get(it, 2 if kind == 'heal' else 1):
                        bag.append(it)
                        break
            t['items'] = [self.id(b) for b in bag] + [0] * (4 - len(bag))
        return stage
