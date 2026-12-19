#include "system/haven.h"

static unsigned ctr_shared_borrows, ctr_shared_opens;

unsigned ctr_haven_shared_count(void)
{
    unsigned n=ctr_shared_opens;
    ctr_shared_opens=0;
    return n;
}

/* Only the 3DS cooperative scheduler serializes all game FS accesses.
 * Host battle-map workers may run through seek + read concurrently.
 * Exclude mod layers, SDAT, nonstandard paths and prefetchers. */
static int ctr_share_path(const char *path)
{
#ifdef __3DS__
    if (!CTR_HAVEN_ACTIVE || bw_thread_beside()) return 0;
    const char *root=bw_data_root();
    if (!root || !*root) return 0;
    size_t n=strlen(root);
    if (strncmp(root,path,n)) return 0;
    const char *p=path+n;
    return strlen(p)==8 && !memcmp(p,"/a/",3) && p[4]=='/' && p[6]=='/' &&
           (unsigned)(p[3]-'0')<=9 && (unsigned)(p[5]-'0')<=9 &&
           (unsigned)(p[7]-'0')<=9;
#else
    (void)path;
    return 0;
#endif
}

/* busy counts live opens, including any borrower awaiting claim_slot.
 * At most 4096 slots can be live. The first additional borrower must
 * invalidate the original slot's physical position under the pool lock.
 * Logical positions remain independent in each BwFsRecord. */
static void ctr_join_archive(OpenFile *o)
{
    if (o->busy==1) {
        for (u32 i=0;i<g_nslots;++i) {
            BwFsSlot *s=slot_at(i);
            if (s->used && s->fp==o->fp) s->at_ok=0;
        }
    }
    ++ctr_shared_borrows;
}

/* Page fills and direct reads can both establish a cached physical
 * offset. Invalidate it before returning to the game, including on the
 * last read before the other borrower closes. The SDK's archive probe
 * and slot_image already invalidate at_ok before their own seeks. */
static void ctr_forget_shared_position(BwFsSlot *s)
{
    for (u32 i=0;i<OPEN_MAX_IDLE;++i) {
        if (g_open[i].fp==s->fp) {
            if (g_open[i].busy>1) s->at_ok=0;
            return;
        }
    }
}
