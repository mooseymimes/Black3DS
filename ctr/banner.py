"""Convert the supplied IRBO banner to the Homebrew Launcher's SMDH format."""
from pathlib import Path
import json
import os
import struct
import subprocess
import sys
import zlib

assets, build = map(Path, sys.argv[1:])
meta = json.loads((assets / 'eidos_manifest.json').read_text())
if meta['gamecode'] != 'IRBO' or meta['rom_sha1'] != '26ad0b9967aa279c4a266ee69f52b9b2332399a5':
    raise SystemExit('These game code bindings require the English IRBO release.')
banner = (assets / "banner.bin").read_bytes()
palette = struct.unpack_from('<16H', banner, 0x220)


def chunk(tag, payload):
    return (struct.pack('>I', len(payload)) + tag + payload +
            struct.pack('>I', zlib.crc32(tag + payload)))


def resource(size):
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        v = (2*y+1)*16//size
        for x in range(size):
            u = (2*x+1)*16//size
            tile = (v//8)*4 + u//8
            pair = banner[0x20 + 32*tile + 4*(v%8) + (u%8)//2]
            index = (pair >> (4*(u%2))) & 15
            color = palette[index] if index else 0
            rows.extend(((color >> n) & 31)*255//31 for n in (0, 5, 10))
    header = struct.pack('>IIBBBBB', size, size, 8, 2, 0, 0, 0)
    dest = build / f'banner-{size}.png'
    dest.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) +
                     chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
    return dest


title = {'lab': 'Black3DS - Battle Lab', 'cards': 'Black3DS - Save Cards'}.get(
    os.environ.get('ATLAS_VARIANT'), 'Black3DS')
subprocess.run(['smdhtool', '--create', title, 'Unofficial Nintendo 3DS port',
                'Black3DS / Eidos', resource(48), build / 'Black3DS.smdh',
                resource(24)], check=True)
