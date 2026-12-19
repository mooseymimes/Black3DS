"""Stage immutable encounter files before the title, outside gameplay."""
from pathlib import Path
import sys


def patch(root):
    path = root / 'sdk/fs.c'
    src = path.read_text()
    code = Path(__file__).with_suffix('.inc').read_text()

    def edit(anchor, replacement):
        nonlocal src
        if src.count(anchor) != 1:
            raise RuntimeError('Unexpected Haven hook ' + anchor)
        src = src.replace(anchor, replacement)

    start = '/* Common battle files on the supplied'
    target = '/* Open host file `host_path`'
    if start in src:
        src = src[:src.index(start)] + src[src.index(target):]
    edit(target, code + '\n' + target)
    if 'kept = may ? haven_whole(' not in src:
        edit('    kept = may ? kept_find(host_path, &klen) : NULL;',
             '''    kept = may ? haven_whole(host_path, &klen) : NULL;
    if (!kept && may) kept = kept_find(host_path, &klen);''')
        edit('    if (id==21) ctr_field_reads.active=1;',
             '''    if (id==10) haven_start();
    if (id==21) ctr_field_reads.active=1;''')
        edit('        if (!ctr_stream.status) {',
             '''        if (haven_has_graphics()) return;
        if (!ctr_stream.status) {''')
        anchor = '        memcpy(dst, s->mem + r->base + r->pos, (size_t)len);'
        edit(anchor, anchor + '\n        haven_memory_hit(s->mem,(u32)len);')
        anchor = '    } else if (ctr_brook_field_read(s,'
        edit(anchor, '''    } else if (haven_read(s, r->base+r->pos, dst, (u32)len)) {
        got = (size_t)len;
''' + anchor)
    if src != path.read_text():
        path.write_text(src)


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
