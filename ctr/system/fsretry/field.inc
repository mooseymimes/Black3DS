/* A battle can evict the entire 4 KiB page cache. Save just the small
 * immutable NARC ranges the field actually used. A battle neither fills
 * this FIFO nor evicts from it. It never holds a FILE or a game pointer.
 * As for ctr_pages, the 3DS game token serializes all accesses. */
#include "system/stride.h"
enum { CTR_FIELD_BYTES=88*1024, CTR_FIELD_SLOTS=448, CTR_FIELD_MAX=3072 };
typedef struct {
    u32 size, start, offset;
    /* Three decimal digits leave room for larger field reads without
     * growing either of the fixed-size range tables. */
    u32 archive:10, length:22;
} CtrFieldRange;
/* Only this FIFO has a 3 KiB length cap. Reuse the spare length bits
 * for a ring of ranges in each bucket, oldest immediately after newest.
 * This keeps both insertion and FIFO removal constant time. */
typedef struct {
    u32 size, start, offset;
    u32 archive:10, length:12, next:10;
} CtrSmallRange;
_Static_assert(CTR_FIELD_MAX<4096 && CTR_FIELD_SLOTS<=1024,"field range bits");
static struct {
    CtrSmallRange range[CTR_FIELD_SLOTS];
    u16 newest[256]; /* one based, zero for an empty bucket */
    u8 bytes[CTR_FIELD_BYTES];
    char prefix[80];
    u32 first, count, next, used, hits, served;
    int active;
} ctr_field_reads;
_Static_assert(sizeof ctr_field_reads<=96*1024,"field range budget");

static u32 ctr_field_bucket(u32 id,u32 pos,u32 len)
{
    return ((pos+id*313u+len*13u)*2654435761u)>>24;
}

/* Party, summary and other full-screen menus unload the field without
 * starting a battle. Stop filling both field FIFOs until overlay 21 is
 * loaded again. Menus that leave the field resident need no special IDs. */
void ctr_field_leave(void)
{
    ctr_field_reads.active=0;
}

void ctr_read_cache_stats(unsigned *hits, unsigned *bytes)
{
    *hits=ctr_field_reads.hits;
    *bytes=ctr_field_reads.served;
    ctr_field_reads.hits=ctr_field_reads.served=0;
}

/* All callers already verified /a/D/D/D and the open file's bounds.
 * Compare the entire prefix too. A new data root discards old ranges. */
static int ctr_field_find(const OpenFile *o, size_t n, u32 pos, void *dst, u32 len,
                          CtrFieldRange *request)
{
    const char *p=o->path+n-8;
    const u16 id=(u16)(100*(p[3]-'0')+10*(p[5]-'0')+(p[7]-'0'));
    if (memcmp(ctr_field_reads.prefix,o->path,n-8) || ctr_field_reads.prefix[n-8]) {
        memcpy(ctr_field_reads.prefix,o->path,n-8);
        ctr_field_reads.prefix[n-8]=0;
        ctr_field_reads.first=ctr_field_reads.count=0;
        ctr_field_reads.next=ctr_field_reads.used=0;
        memset(ctr_field_reads.newest,0,sizeof ctr_field_reads.newest);
    }
    const u32 last=ctr_field_reads.newest[ctr_field_bucket(id,pos,len)];
    for (u32 i=last-1; last;) {
        const CtrSmallRange *r=&ctr_field_reads.range[i];
        if (r->archive==id && r->start==pos && r->length==len && r->size==o->end) {
            u32 first=CTR_FIELD_BYTES-r->offset;
            if (first>len) first=len;
            memcpy(dst,ctr_field_reads.bytes+r->offset,first);
            if (len>first) memcpy((u8 *)dst+first,ctr_field_reads.bytes,len-first);
            ++ctr_field_reads.hits;
            ctr_field_reads.served+=len;
            return 1;
        }
        i=r->next;
        if (i==last-1) break;
    }
    *request=(CtrFieldRange){o->end,pos,0,id,(u16)len};
    return 0;
}

/* Evict FIFO records before reusing their bytes. Splitting the copy at
 * the end of the ring leaves no gaps to account for after a wrap. */
static void ctr_field_keep(CtrFieldRange request, const void *src)
{
    u32 n=request.length;
    while (ctr_field_reads.count==CTR_FIELD_SLOTS || ctr_field_reads.used+n>CTR_FIELD_BYTES) {
        const CtrSmallRange *old=&ctr_field_reads.range[ctr_field_reads.first];
        u16 *last=&ctr_field_reads.newest[ctr_field_bucket(old->archive,old->start,old->length)];
        if (*last==ctr_field_reads.first+1) *last=0;
        else ctr_field_reads.range[*last-1].next=old->next;
        ctr_field_reads.used-=old->length;
        if (++ctr_field_reads.first==CTR_FIELD_SLOTS) ctr_field_reads.first=0;
        --ctr_field_reads.count;
    }
    request.offset=ctr_field_reads.next;
    u32 first=CTR_FIELD_BYTES-request.offset;
    if (first>n) first=n;
    memcpy(ctr_field_reads.bytes+request.offset,src,first);
    if (n>first) memcpy(ctr_field_reads.bytes,(const u8 *)src+first,n-first);
    u32 i=ctr_field_reads.first+ctr_field_reads.count++;
    if (i>=CTR_FIELD_SLOTS) i-=CTR_FIELD_SLOTS;
    u16 *last=&ctr_field_reads.newest[ctr_field_bucket(request.archive,request.start,n)];
    u32 next=i;
    if (*last) {
        CtrSmallRange *tail=&ctr_field_reads.range[*last-1];
        next=tail->next;
        tail->next=i;
    }
    ctr_field_reads.range[i]=(CtrSmallRange){request.size,request.start,request.offset,
                                             request.archive,n,next};
    *last=(u16)(i+1);
    ctr_field_reads.used+=n;
    ctr_field_reads.next+=n;
    if (ctr_field_reads.next>=CTR_FIELD_BYTES) ctr_field_reads.next-=CTR_FIELD_BYTES;
}
