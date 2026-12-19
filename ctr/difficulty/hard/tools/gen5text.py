"""Gen 5 message (text) file decoding."""
import struct


def decode_file(data):
    sections, entries, _size, _unk = struct.unpack_from('<HHII', data, 0)
    sec_off = struct.unpack_from('<I', data, 12)[0]
    out = []
    for i in range(entries):
        off, length, _ = struct.unpack_from('<IHH', data, sec_off + 4 + i * 8)
        enc = struct.unpack_from('<%dH' % length, data, sec_off + off)
        key = enc[-1] ^ 0xFFFF
        dec = [0] * length
        for j in range(length - 1, -1, -1):
            dec[j] = enc[j] ^ key
            key = ((key >> 3) | (key << 13)) & 0xFFFF
        if dec and dec[0] == 0xF100:
            # 9-bit packed string
            bits, nbits, chars, done = 0, 0, [], False
            for w in dec[1:]:
                if done or w == 0xFFFF:
                    break
                bits |= w << nbits
                nbits += 16
                while nbits >= 9:
                    c = bits & 0x1FF
                    bits >>= 9
                    nbits -= 9
                    if c == 0x1FF:
                        done = True
                        break
                    chars.append(c)
            dec = chars + [0xFFFF]
            length = len(dec)
        s = []
        j = 0
        while j < length:
            c = dec[j]
            if c == 0xFFFF:
                break
            if c == 0xFFFE:
                s.append('\\n')
            elif c == 0xF000:
                argc = dec[j + 2] if j + 2 < length else 0
                s.append('[VAR %04X]' % dec[j + 1])
                j += 2 + argc
            elif c < 0xD800:
                s.append(chr(c))
            else:
                s.append('?')
            j += 1
        out.append(''.join(s))
    return out
