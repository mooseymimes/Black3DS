"""Connect the asynchronous cache to unmodified, immutable archive paths."""
from pathlib import Path
import sys


def patch(root):
    path = root / 'sdk/fs.c'
    src = path.read_text()
    if 'static int sprint_read(' in src:
        return

    def edit(before, after):
        nonlocal src
        if src.count(before) != 1:
            raise RuntimeError('Unexpected Sprint hook ' + before)
        src = src.replace(before, after)

    marker = '/* Open host file ' + chr(96) + 'host_path'
    edit(marker, '''#include "system/sprint.h"
extern void ctr_sprint_start(const char *);
extern const unsigned char *ctr_sprint_whole(const char *,unsigned *);
extern int ctr_sprint_span(const char *,unsigned,unsigned,void *,unsigned);
extern void ctr_sprint_memory_hit(const unsigned char *,unsigned);
static int sprint_requested;
int ctr_sprint_old;
unsigned ctr_sprint_pending;

static void sprint_request(void)
{
    const char *root=bw_data_root();
    if (!root || !*root || sprint_requested || bw_thread_beside()) return;
    int saved=errno;
    char path[96];
    int n=snprintf(path,sizeof path,"%s/a/0/2/3",root);
    sprint_requested=1;
    ctr_sprint_pending=0;
    if (n>0 && (size_t)n<sizeof path && kept_may(path)) ctr_sprint_start(root);
    errno=saved;
}

/* Count only submitted frames. Skipped updates and HOME suspension do
 * not advance this gate. No stream or game pointer outlives the call. */
int ctr_sprint_displayed(int field,int visible)
{
    if (!ctr_sprint_pending) return 0;
    if (!field) {
        ctr_sprint_pending=0;
        return 0;
    }
    if (visible || !--ctr_sprint_pending) {
        sprint_request();
        return sprint_requested;
    }
    return 0;
}

static int sprint_read(const BwFsSlot *s,u32 pos,void *dst,u32 len)
{
    if (!sprint_requested) return 0;
    for (unsigned i=0;i<OPEN_MAX_IDLE;++i) {
        const OpenFile *o=&g_open[i];
        if (o->fp==s->fp && o->busy)
            return ctr_sprint_span(o->path,o->end,pos,dst,len);
    }
    return 0;
}

''' + marker)
    anchor = '    if (!kept && may) kept = kept_find(host_path, &klen);'
    edit(anchor, '''    if (CTR_SPRINT_ACTIVE && !kept && may && sprint_requested) {
        unsigned length;
        kept=ctr_sprint_whole(host_path,&length);
        if (kept) klen=length;
    }
''' + anchor)
    anchor = '    if (id==10) haven_start();'
    edit(anchor, anchor + '''
    if (CTR_SPRINT_ACTIVE && !sprint_requested) {
        if (id==21 && ctr_sprint_old) {
            /* Continue can take 167 updates from overlay 21 to a wide
             * field view. Allow that transition even at full display rate. */
            if (!bw_thread_beside()) ctr_sprint_pending=180;
        } else if (id==21 || id==73 || (id>=75 && id<=81))
            sprint_request();
    }''')
    anchor = '        haven_memory_hit(s->mem,(u32)len);'
    edit(anchor, anchor + '''
        if (CTR_SPRINT_ACTIVE && sprint_requested) ctr_sprint_memory_hit(s->mem,(u32)len);''')
    anchor = '    } else if (brook_audio_read(s,'
    edit(anchor, '''    } else if (CTR_SPRINT_ACTIVE && sprint_read(s,r->base+r->pos,dst,(u32)len)) {
        got=(size_t)len;
''' + anchor)
    path.write_text(src)


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
