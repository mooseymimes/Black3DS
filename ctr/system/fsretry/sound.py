"""Install the bounded sound cache after the archive page hooks."""
from pathlib import Path
import sys


def patch(root):
    path = root / 'sdk/fs.c'
    src = path.read_text()
    code = Path(__file__).with_suffix('.inc').read_text()
    anchor = '/* FS_ReadFile: bytes read'
    first = '/* The sound driver requests some SWAR'
    if first in src:
        src = src[:src.index(first)] + src[src.index(anchor):]
    if src.count(anchor) != 1:
        raise RuntimeError('Unexpected read implementation')
    src = src.replace(anchor, code + '\n' + anchor)
    if 'BrookSound *sound_request' not in src:
        for marker, before in (
            ('    CtrFieldRange brook_request = {0};', '    BrookSound *sound_request = NULL;\n'),
            ('    } else if (ctr_read_page(s, r->base + r->pos, dst, (u32)len)) {',
             '''    } else if (brook_audio_read(s, r->base+r->pos, dst, (u32)len,
                                r->size-r->pos, &sound_request)) {
        got = (size_t)len;
'''),
            ('    r->pos += (u32)got;', '''    if (sound_request && got == (size_t)len)
        brook_audio_keep(sound_request, r->base+r->pos, dst, (u32)len, r->size-r->pos);
''')):
            if src.count(marker) != 1:
                raise RuntimeError('Unexpected file hook ' + marker)
            src = src.replace(marker, before + marker)
    if path.read_text() != src:
        path.write_text(src)


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
