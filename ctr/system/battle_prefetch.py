"""Read immutable battle and menu images at startup, before the first encounter."""
from pathlib import Path
import sys


def patch(root):
    arm = root / 'sdk/armdata.c'
    if arm.exists():
        body = arm.read_text()
        if 'ctr_copy_overlay(' not in body:
            old = '''            const void *src = bw_ovl_file_bytes((u32)img->overlay, r->image_addr, r->size);
            if (src == NULL) {'''
            if body.count(old) != 1:
                raise RuntimeError('Unexpected overlay destination')
            body = body.replace(old, '''            extern int ctr_copy_overlay(u32, u32, u32, u8 *);
            if (!ctr_copy_overlay((u32)img->overlay, r->image_addr, r->size, dst)) {''')
            body = body.replace('            memcpy(dst, src, r->size);\n        } else if (r->copy) {',
                                '        } else if (r->copy) {')
            arm.write_text(body)
    # Measure SD waits separately from loading code images. Keep the SDK's
    # seek/short-read/error paths intact. All hooks stay in the build copy.
    for unit,anchor,hooks in (
        ('fs.c', '#include "vfs.h"', '''
static FILE *ctr_timed_open(const char *path,const char *mode)
{
    unsigned long long start=CTR_START();
    FILE *f=fopen(path,mode);
    CTR_END(METRIC_OPEN,start);
    return f;
}
static size_t ctr_timed_read(void *buf,size_t size,size_t count,FILE *f)
{
    unsigned long long start=CTR_START();
    size_t got=fread(buf,size,count,f);
    CTR_END(METRIC_ARCHIVE,start);
    return got;
}
#define fopen ctr_timed_open
#define fread ctr_timed_read
'''),
        ('overlay.c', 'static void overlay_log(const char *what, u32 id)', None)):
        src = root / 'sdk' / unit
        body = src.read_text()
        if unit == 'overlay.c' and 'ctr_field_leave(' not in body:
            unload = '        g_loaded[d->id] = 0;'
            if body.count(unload) != 1:
                raise RuntimeError('Unexpected overlay unload')
            body = body.replace(unload, unload + '''
        if (d->id == 21) {
            extern void ctr_field_leave(void);
            ctr_field_leave();
        }''')
            if '/* Black3DS load timing */' in body:
                src.write_text(body)
        if '/* Black3DS load timing */' in body:
            continue
        if body.count(anchor) != 1:
            raise RuntimeError(f'Unexpected loading hook in {src}')
        include = '/* Black3DS load timing */\n#include "telemetry.h"\n'
        if hooks:
            body = body.replace(anchor, anchor+'\n'+include+hooks)
        else:
            body = body.replace(anchor, include+anchor)
            begin = '    if (!FS_LoadOverlayInfo(&info, target, id)'
            first = body.index(begin,body.index('BOOL FS_LoadOverlay(u32 target, u32 id)'))
            body = body[:first]+'    unsigned long long ctr_begin=CTR_START();\n'+body[first:]
            end = '    FS_StartOverlay(&info);'
            if body.count(end) != 1:
                raise RuntimeError('Missing overlay start')
            body = body.replace(end, end+'''
    CTR_END(METRIC_OVERLAY,ctr_begin);
    extern void ctr_prefetch_overlay(u32);
    ctr_prefetch_overlay(id);''')
        src.write_text(body)
    path = root / 'sdk/overlay_image.c'
    code = path.read_text()
    if 'ctr_release_idle_archives' not in code:
        old = '            f->bytes = read_whole(path, &f->size);'
        if code.count(old) != 1:
            raise RuntimeError('Unexpected overlay file loader')
        code = code.replace('#include <stdio.h>', '#include <stdio.h>\n#include <errno.h>')
        loop = '    for (k = 0; k < 2 && f->bytes == NULL; k++) {'
        if code.count(loop) != 1:
            raise RuntimeError('Unexpected overlay directory lookup')
        code = code.replace(loop, '''    /* The English table describes the two on-disk directories exactly.
     * Other languages still need the original lookup and conversion. */
    const BwOverlayDesc *desc = bw_lang_active() ? NULL : bw_overlay_desc(id);
    u32 need = desc ? desc->ram_size : 0;
    u32 first = desc && !(desc->compressed & 0x01000000u);
    for (k = first; k < (desc ? first+1 : 2) && !f->bytes; k++) {''')
        code = code.replace(old, '''
            errno = 0;
            f->bytes = read_whole(path, &f->size);
            if ((!f->bytes || f->size < need) && (desc || k || errno != ENOENT)) {
                unsigned error = f->bytes || !errno ? EIO : (unsigned)errno;
                extern void ctr_release_idle_archives(void);
                extern void ctr_event(const char *,unsigned,unsigned);
                free(f->bytes);
                f->size = 0;
                ctr_release_idle_archives();
                f->bytes = read_whole(path, &f->size);
                int ok = f->bytes && f->size >= need;
                ctr_event(ok ? "overlay recovered" : "overlay read failed",id,error);
                if (!ok) {
                    free(f->bytes);
                    f->bytes = NULL;
                    f->size = 0;
                }
            }''')
        path.write_text(code)
    anchor = 'static void load_file(u32 id)'
    if 'int ctr_copy_overlay(' in code:
        first = code.index('/* Called before the overlay\'s BSS')
        code = code[:first] + code[code.index(anchor, first):]
    else:
        if code.count(anchor)!=1:
            raise RuntimeError('Unexpected overlay loader')
        code = code.replace('                ctr_release_idle_archives();',
                            '                ctr_prepare_retry(error);')
        code = code.replace('                extern void ctr_release_idle_archives(void);\n', '')
    code = code.replace(anchor,Path(__file__).with_name('overlay_copy.inc').read_text()+'\n'+anchor)
    def replace(old, new):
        nonlocal code
        if code.count(old) != 1:
            raise RuntimeError(f'Unexpected overlay loader in {path}: {old}')
        code = code.replace(old, new)

    if 'ctr_menu_image_take(id,NULL);' not in code:
        replace('        ctr_drop_overlay(&g_files[id]);',
                '        ctr_menu_image_take(id,NULL);\n        ctr_drop_overlay(&g_files[id]);')
        replace('    ctr_drop_overlay(f);\n    if (bytes == NULL',
                '    ctr_menu_image_take(id,NULL);\n    ctr_drop_overlay(f);\n    if (bytes == NULL')
    anchor = 'static void provider_load(const BwOverlayDesc *d)'
    comment = '/* Cache just the source bytes in the existing OvlFile table.'
    if 'static void ctr_warm_battle(' in code:
        # Also upgrade an existing four-image staging directory.
        first = code.index(comment)
        code = code[:first] + code[code.index(anchor, first):]
    else:
        replace('    u16  ctr_charge;', '    u8   ctr_hold;\n    u16  ctr_charge;')
        replace('static u32 ctr_overlay_bytes;', '''static u32 ctr_overlay_bytes;
enum { CTR_HOLD_BATTLE = 1, CTR_HOLD_FIELD = 2 };''')
        replace('    if (ok && f->bytes && f->size && f->size <= 4096u) {',
            '''    if (ok && f->ctr_hold) return;
    if (ok && f->bytes && f->size && f->size <= 4096u) {''')
        replace('    withdraw_passed(d->id);',
                '    ctr_warm_battle();\n    withdraw_passed(d->id);')
    replace(anchor, '''/* Cache just the source bytes in the existing OvlFile table. Do not
 * install an overlay early: loading still restores its data, clears BSS,
 * binds objects and relocates pointers for every encounter. A failed
 * preload is retried by the normal loader if the game needs that file. */
#include "system/tempo.h"
static void ctr_warm_battle(void)
{
    static int attempted;
    static const struct { u32 id, size; } images[] = {
        {93,252448},{94,84416},{95,26560},{96,10432},
        /* Trainer intro, battle UI, Bag and party, 46,464 bytes total. */
        {73,640},{74,544},{76,672},{92,2112},{196,480},{197,12256},{198,29760}
    };
    unsigned ready=0,bytes=0;
    if (attempted) return;
    attempted=1;
    if (bw_lang_active()) return;
    const unsigned count=CTR_TEMPO_ACTIVE ? sizeof images/sizeof images[0] : 4;
    for (u32 i=0;i<count;++i) {
        u32 id=images[i].id;
        OvlFile *f=&g_files[id];
        if (f->tried || f->bytes) continue;
        if (i>=4) {
            const BwOverlayDesc *d=bw_overlay_desc(id);
            if (!d || d->ram_size!=images[i].size) continue;
        }
        load_file(id);
        if (!f->bytes || f->size!=images[i].size) {
            ctr_drop_overlay(f);
            continue;
        }
        f->ctr_hold=CTR_HOLD_BATTLE;
        bytes+=f->size;
        ++ready;
    }
    extern void ctr_event(const char *,unsigned,unsigned);
    ctr_event("battle preload",ready,bytes);
}

''' + anchor)
    if code != path.read_text():
        path.write_text(code)


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
