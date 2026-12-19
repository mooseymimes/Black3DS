"""Pokemon Black trainer data (a/0/9/2 trdata, a/0/9/3 trpoke) <-> Python objects.

trdata (20 bytes):
  0 u8  format flags (bit0: custom moves, bit1: held items)
  1 u8  trainer class
  2 u8  battle type (0 single, 1 double, 2 triple, 3 rotation)
  3 u8  party count
  4 u16 items[4]
 12 u32 AI flags
 16 u8  healer flag
 17 u8  prize money multiplier
 18 u16 post-battle item

trpoke entry: u8 difficulty (IV = difficulty*31/255), u8 gender/ability, u8 level,
  u8 pad, u16 species, u16 form, [u16 held item], [u16 moves[4]]
"""
import struct

from ndsrom import Narc
from gen5text import decode_file

TRDATA = 'a/0/9/2'
TRPOKE = 'a/0/9/3'
MSG = 'a/0/0/2'


class Names:
    def __init__(self, rom):
        txt = Narc.parse(rom.get_file(MSG))
        self.species = decode_file(txt.files[70])
        self.moves = decode_file(txt.files[203])
        self.items = decode_file(txt.files[54])
        self.abilities = decode_file(txt.files[182])
        self.trainers = decode_file(txt.files[190])
        self.classes = decode_file(txt.files[191])

    @staticmethod
    def lookup(table, name):
        if isinstance(name, int):
            return name
        low = name.lower()
        for i, n in enumerate(table):
            if n.lower() == low:
                return i
        raise KeyError(name)


def load(rom):
    tr = Narc.parse(rom.get_file(TRDATA))
    pk = Narc.parse(rom.get_file(TRPOKE))
    out = []
    for idx, (t, p) in enumerate(zip(tr.files, pk.files)):
        if len(t) < 20:
            out.append({'id': idx, 'raw': t.hex(), 'party_raw': p.hex()})
            continue
        fmt, cls, btype, count = t[0], t[1], t[2], t[3]
        items = list(struct.unpack_from('<4H', t, 4))
        ai, = struct.unpack_from('<I', t, 12)
        healer, money, post_item = t[16], t[17], struct.unpack_from('<H', t, 18)[0]
        size = 8 + (2 if fmt & 2 else 0) + (8 if fmt & 1 else 0)
        party = []
        for i in range(count):
            e = p[i * size:(i + 1) * size]
            mon = {
                'difficulty': e[0], 'gender_ability': e[1], 'level': e[2], 'pad': e[3],
                'species': struct.unpack_from('<H', e, 4)[0],
                'form': struct.unpack_from('<H', e, 6)[0],
            }
            o = 8
            if fmt & 2:
                mon['item'] = struct.unpack_from('<H', e, o)[0]
                o += 2
            if fmt & 1:
                mon['moves'] = list(struct.unpack_from('<4H', e, o))
            party.append(mon)
        out.append({'id': idx, 'format': fmt, 'class': cls, 'battle_type': btype, 'items': items, 'ai': ai,
                    'healer': healer, 'money': money, 'post_item': post_item,
                    'extra': t[20:].hex(), 'party': party})
    return out


def build(trainers):
    tr, pk = [], []
    for t in trainers:
        if 'raw' in t:
            tr.append(bytes.fromhex(t['raw']))
            pk.append(bytes.fromhex(t['party_raw']))
            continue
        party = t['party']
        has_items = any(m.get('item') for m in party)
        has_moves = any(m.get('moves') and any(m['moves']) for m in party)
        fmt = t.get('format', 0) | (1 if has_moves else 0) | (2 if has_items else 0)
        head = struct.pack('<BBBB4HIBBH', fmt, t['class'], t['battle_type'], len(party),
                           *t['items'], t['ai'], t['healer'], t['money'], t['post_item'])
        tr.append(head + bytes.fromhex(t.get('extra', '')))
        blob = bytearray()
        for m in party:
            blob += struct.pack('<BBBBHH', m['difficulty'], m['gender_ability'], m['level'],
                                m.get('pad', 0), m['species'], m['form'])
            if fmt & 2:
                blob += struct.pack('<H', m.get('item', 0))
            if fmt & 1:
                blob += struct.pack('<4H', *(m.get('moves') or [0, 0, 0, 0]))
        pk.append(bytes(blob))
    return Narc(tr).build(), Narc(pk).build()


def save(rom, trainers):
    tr, pk = build(trainers)
    rom.set_file(TRDATA, tr)
    rom.set_file(TRPOKE, pk)
