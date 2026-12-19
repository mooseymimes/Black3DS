"""Parse and assemble local NARC archives in memory."""
import struct


class Narc:
    def __init__(self, files=None):
        self.files = files or []

    @classmethod
    def parse(cls, data):
        assert data[:4] == b'NARC', 'not a NARC'
        off = struct.unpack_from('<H', data, 0x0C)[0]
        assert data[off:off + 4] == b'BTAF'
        btaf_size, count = struct.unpack_from('<IH', data, off + 4)
        entries = [struct.unpack_from('<II', data, off + 12 + i * 8) for i in range(count)]
        off += btaf_size
        assert data[off:off + 4] == b'BTNF'
        off += struct.unpack_from('<I', data, off + 4)[0]
        assert data[off:off + 4] == b'GMIF'
        base = off + 8
        return cls([bytes(data[base + s:base + e]) for s, e in entries])

    def build(self):
        gmif = bytearray()
        entries = []
        for f in self.files:
            start = len(gmif)
            gmif += f
            entries.append((start, len(gmif)))
            while len(gmif) % 4:
                gmif += b'\xFF'
        btaf = b'BTAF' + struct.pack('<IHH', 12 + 8 * len(entries), len(entries), 0)
        btaf += b''.join(struct.pack('<II', s, e) for s, e in entries)
        btnf = b'BTNF' + struct.pack('<IIHH', 16, 4, 0, 1)
        gmif = b'GMIF' + struct.pack('<I', 8 + len(gmif)) + bytes(gmif)
        body = btaf + btnf + gmif
        hdr = b'NARC' + struct.pack('<HHIHH', 0xFFFE, 0x0100, 16 + len(body), 16, 3)
        return hdr + body
