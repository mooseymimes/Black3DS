"""Stage bounded archive reads, stream reuse and open recovery on 3DS."""
from pathlib import Path
import sys


def patch(root: Path) -> None:
    path = root / "sdk" / "fs.c"
    source = path.read_text(encoding="utf-8")

    def edit(before: str, after: str) -> None:
        nonlocal source
        if source.count(before) != 1:
            raise RuntimeError(f"Unexpected Eidos revision in {path}: {before!r}")
        source = source.replace(before, after)

    # perf.py introduced a 4 KiB prefix per stream. Replace it here so that
    # updating an already staged build needs only this script, as does a
    # refresh after changing the cache helper.
    cache = Path(__file__).with_name("field.inc").read_text(encoding="utf-8")
    cache += "\n" + Path(__file__).with_name("brook.inc").read_text(encoding="utf-8")
    cache += "\n" + Path(__file__).with_name("pages.inc").read_text(encoding="utf-8")
    cache += "\n" + Path(__file__).with_name("encounter.inc").read_text(encoding="utf-8")
    marker = "/* Black3DS archive pages */"
    if marker in source:
        begin = source.index(marker)
    else:
        edit("    u32 prefix_size;\n    u8 prefix[4096];\n", "")
        edit("        o->prefix_size = 0;\n", "")
        edit("} else if (ctr_read_prefix(s,", "} else if (ctr_read_page(s,")
        begin = source.index("static int ctr_read_prefix(")
    end = source.index("/* FS_ReadFile: bytes read", begin)
    source = source[:begin] + marker + "\n" + cache.rstrip() + "\n\n" + source[end:]
    if 'CtrFieldRange brook_request' not in source:
        anchor = '    size_t got;\n\n    if (len < 0) {'
        edit(anchor, '    CtrFieldRange brook_request = {0};\n' + anchor)
        anchor = '    } else if (ctr_read_page(s, r->base + r->pos, dst, (u32)len)) {'
        edit(anchor, '''    } else if (ctr_brook_field_read(s, r->base + r->pos, dst, (u32)len, &brook_request)) {
        got = (size_t)len;
''' + anchor)
        anchor = '    r->pos += (u32)got;'
        edit(anchor, '''    if (brook_request.length && got == (size_t)len)
        ctr_brook_field_keep(brook_request, dst);
''' + anchor)
    # The table includes active slots. During an encounter 16 or more can
    # be busy simultaneously. Keep room for short-lived sprite reads, but
    # do not retain another idle descriptor for the same path.
    for size in (16,32,48):
        old=f"#define OPEN_MAX_IDLE {size}u"
        if old in source:
            edit(old,"#define OPEN_MAX_IDLE 24u")
    if '/* Retain one idle stream per path. */' in source:
        source=source.replace('waiting=12;', 'waiting=4;').replace('waiting>=12','waiting>=4')
    if '/* Retain one idle stream per path. */' not in source:
        edit("""            g_open[i].busy = 0;
            g_open[i].tick = ++g_open_tick;""", """            /* Retain one idle stream per path. */
            unsigned waiting=0,live=0,victim=i,twin=0;
            for (unsigned j=0;j<OPEN_MAX_IDLE;++j) {
                if (!g_open[j].fp) continue;
                ++live;
                if (g_open[j].busy) continue;
                ++waiting;
                if (victim==i || g_open[j].tick<g_open[victim].tick) victim=j;
                if (!strcmp(g_open[j].path,g_open[i].path)) {
                    twin=1;
                    victim=j;
                    break;
                }
            }
            g_open[i].busy = 0;
            g_open[i].tick = ++g_open_tick;
            if (twin || waiting>=ctr_idle_limit || (waiting>=4 && live>16)) {
                char *old=g_open[victim].path;
                FILE *old_fp=g_open[victim].fp;
                memset(&g_open[victim],0,sizeof(g_open[victim]));
                bw_shared_unlock();
                free(old);
                fclose(old_fp);
                return;
            }""")
    if 'static unsigned ctr_idle_limit' not in source:
        anchor='/* A slot is done with its host file: it waits for the next open, or closes.\n'
        edit(anchor,'''/* Every room change opens the same dozen archives. Outside battles, where
 * few files are open at once, let more of them wait for the next one. The
 * total stays below what an encounter already holds. */
static unsigned ctr_idle_limit=4;

'''+anchor)
    if 'const u32 ctr_capacity=' not in source:
        anchor = '    strcpy(copy, path);\n    bw_shared_lock();\n    for (i = 0; i < OPEN_MAX_IDLE; i++) {'
        edit(anchor,'''    strcpy(copy, path);
    /* Leave the field's original descriptor budget intact. Extra slots
     * only serve the one-shot sprite reads while battle code is active. */
    extern int bw_overlay_is_loaded(u32);
    const u32 ctr_capacity=bw_overlay_is_loaded(93) ? OPEN_MAX_IDLE : 16u;
    bw_shared_lock();
    for (i = 0; i < ctr_capacity; i++) {''')
    if 'void ctr_release_idle_archives(' not in source:
        anchor="/* Whether a file's bytes may be kept: it lies in the game's own data folder. */"
        edit(anchor,'''void ctr_idle_archives(unsigned limit)
{
    ctr_idle_limit=limit;
    for (;;) {
        unsigned waiting=0,victim=0;
        FILE *fp=NULL;
        char *path=NULL;
        bw_shared_lock();
        for (unsigned j=0;j<OPEN_MAX_IDLE;++j) {
            if (!g_open[j].fp || g_open[j].busy) continue;
            if (!waiting++ || g_open[j].tick<g_open[victim].tick) victim=j;
        }
        if (waiting>limit) {
            fp=g_open[victim].fp;
            path=g_open[victim].path;
            memset(&g_open[victim],0,sizeof g_open[victim]);
        }
        bw_shared_unlock();
        if (!fp) return;
        fclose(fp);
        free(path);
    }
}

void ctr_release_idle_archives(void)
{
    ctr_drop_idle_files();
}

'''+anchor)
    if "static void ctr_drop_idle_files(" in source:
        if path.read_text(encoding="utf-8") != source:
            path.write_text(source, encoding="utf-8")
        return

    edit("#include <stdint.h>", """#include <stdint.h>
#include <errno.h>
#ifdef __3DS__
#include "telemetry.h"
#endif""")
    hook = "void ctr_release_idle_archives(void)"
    edit(hook, """/* Open happens before the normal LRU eviction. If SD resources
 * are tight, release all idle streams and try once more. Detach under
 * the reuse table lock, then close outside it like open_add(). */
static void ctr_drop_idle_files(void)
{
    FILE *files[OPEN_MAX_IDLE];
    char *paths[OPEN_MAX_IDLE];
    u32 count = 0;

    bw_shared_lock();
    for (u32 i = 0; i < OPEN_MAX_IDLE; ++i) {
        OpenFile *o = &g_open[i];
        if (o->fp && !o->busy) {
            files[count] = o->fp;
            paths[count++] = o->path;
            memset(o, 0, sizeof(*o));
        }
    }
    bw_shared_unlock();
    for (u32 i = 0; i < count; ++i) {
        fclose(files[i]);
        free(paths[i]);
    }
}

""" + hook)
    edit("""        fp = fopen(host_path, "rb");
        if (fp == NULL) {
            return -1;
        }""", r"""        fp = fopen(host_path, "rb");
        if (fp == NULL) {
            const int first_error = errno;
            ctr_drop_idle_files();
            fp = fopen(host_path, "rb");
            if (fp == NULL) {
                const int error = errno;
                fprintf(stderr, "CTR archive open failed file=%lu path=%s errno=%d retry=%d\n",
                        (unsigned long)file_id, host_path, first_error, error);
#ifdef __3DS__
                ctr_event("archive open failed", file_id, (unsigned)error);
#endif
                errno = error;
                return -1;
            }
        }""")
    path.write_text(source, encoding="utf-8")


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
