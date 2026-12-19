"""Allow simultaneous NitroFS windows to borrow one immutable SD stream."""
from pathlib import Path
import sys


def patch(root):
    path = root / 'sdk/fs.c'
    src = path.read_text()
    suspend = '#include "system/fsretry/home.inc"'
    if suspend not in src:
        src += '\n' + suspend + '\n'
    if 'unsigned ctr_haven_shared_count(void)' in src:
        if src != path.read_text():
            path.write_text(src)
        return

    def edit(before, after):
        nonlocal src
        if src.count(before) != 1:
            raise RuntimeError('Unexpected SDK stream hook ' + before)
        src = src.replace(before, after)

    edit('    int   busy;\n} OpenFile;',
         '    int   busy;  /* live borrows, 0 while idle */\n} OpenFile;')
    hook = '/* A waiting file of this path and its length; NULL: none. */'
    edit(hook, Path(__file__).with_suffix('.inc').read_text() + '\n' + hook)
    # Only synchronous demand opens may take an already active archive.
    # Keep the old idle-only API for the temporary prefetch slots.
    edit('static FILE *open_take(const char *path, u32 *end)',
         'static FILE *ctr_take(const char *path, u32 *end, int *shared)')
    edit('''        if (o->fp != NULL && !o->busy && strcmp(o->path, path) == 0) {
            o->busy = 1;''',
         '''        if (o->fp != NULL && (!o->busy || shared) && strcmp(o->path, path) == 0) {
            if (o->busy) {
                ctr_join_archive(o);
                *shared = 1;
            }
            ++o->busy;''')
    hook = '/* A file just opened joins the table'
    edit(hook, '''static FILE *open_take(const char *path, u32 *end)
{
    return ctr_take(path, end, NULL);
}

''' + hook)
    hook = '            /* Retain one idle stream per path. */'
    edit(hook, '''            if (g_open[i].busy > 1) {
                --g_open[i].busy;
                --ctr_shared_borrows;
                bw_shared_unlock();
                return;
            }
''' + hook)
    edit('    fp = may ? open_take(host_path, &flen) : NULL;',
         '''    int shared = 0;
    fp = may ? ctr_take(host_path, &flen, ctr_share_path(host_path) ? &shared : NULL) : NULL;''')
    hook = '''    if (claim_slot(r, fp, NULL, 0, rel, base, size, file_id) != 0) {
        open_give(fp);
        return -1;
    }'''
    edit(hook, hook + '\n    if (shared) ++ctr_shared_opens;')
    hook = '    r->pos += (u32)got;'
    edit(hook, '''    if (ctr_shared_borrows && s->at_ok && s->fp)
        ctr_forget_shared_position(s);
''' + hook)
    path.write_text(src)


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
