/* ARC_TOOL_SeekMember reads the header, the name-table size past the FAT,
 * an 8-byte FAT entry, then often a small image or palette. Both offsets
 * can be well beyond 4 KiB. Share recent ranges between open handles and
 * retain them across stream eviction. Only open_add's immutable files in
 * the game's data root qualify. A slot never borrows a pointer to a page.
 *
 * As with the existing FNT cache, only the thread holding the 3DS game
 * token accesses FS. The compositor workers do not call the file layer.
 */
enum { CTR_PAGE_COUNT = 64, CTR_PAGE_SIZE = 4096 };
typedef struct {
    u32 size, start, age;
    char path[80];
} CtrArchivePage;

/* The encounter reader keeps only page indexes. An ordinary read can
 * evict any of these slots at any time, including between idle ticks. */
enum { CTR_STREAM_PAGES = 40 };
typedef struct {
    u32 start, end, first;
} CtrArchiveSpan;
static struct {
    char path[80];
    CtrArchiveSpan spans[3];
    u8 slots[CTR_STREAM_PAGES];
    u32 size, span, count, hits;
    int phase;
    const char *status;
    u32 steps, reads;
} ctr_stream;

static CtrArchivePage ctr_pages[CTR_PAGE_COUNT];
static u8 ctr_page_data[CTR_PAGE_COUNT][CTR_PAGE_SIZE];
static u32 ctr_page_tick;

/* Larger members normally bypass the cache. Only serve a staged member
 * when *every* contributing page is still there. On a miss leave both
 * the destination and file position intact for the SDK's single read. */
static int ctr_staged_member(const OpenFile *o, u32 pos, void *dst, u32 len)
{
    if (o->end != ctr_stream.size || strcmp(o->path, ctr_stream.path)) return 0;
    for (unsigned i=0; i<3; ++i) {
        const CtrArchiveSpan *s = &ctr_stream.spans[i];
        if (pos < s->start || pos+len > s->end) continue;
        u32 first = (pos - s->start) / CTR_PAGE_SIZE;
        u32 last = (pos + len - 1 - s->start) / CTR_PAGE_SIZE;
        if (s->first + last >= ctr_stream.count) return 0;
        for (u32 j=first; j<=last; ++j) {
            const CtrArchivePage *p = &ctr_pages[ctr_stream.slots[s->first+j]];
            if (p->start != s->start+j*CTR_PAGE_SIZE || p->size != o->end ||
                strcmp(p->path, o->path)) return 0;
        }
        ctr_stream.hits += len;
        for (u32 j=first; j<=last; ++j) {
            unsigned slot = ctr_stream.slots[s->first+j];
            u32 off = pos - ctr_pages[slot].start;
            u32 n = CTR_PAGE_SIZE - off;
            if (n > len) n = len;
            memcpy(dst, ctr_page_data[slot] + off, n);
            ctr_pages[slot].age = ++ctr_page_tick;
            dst = (u8 *)dst + n;
            pos += n;
            len -= n;
        }
        return 1;
    }
    return 0;
}

static int ctr_read_page(BwFsSlot *s, u32 pos, void *dst, u32 len)
{
    CtrArchivePage *pages = ctr_pages;
    u8 (*data)[CTR_PAGE_SIZE] = ctr_page_data;
    if (len > CTR_PAGE_SIZE && !ctr_stream.count) return 0;
    const OpenFile *o = NULL;
    for (u32 i = 0; i < OPEN_MAX_IDLE; ++i) {
        if (g_open[i].fp == s->fp) {
            o = &g_open[i];
            break;
        }
    }
    if (!o || pos > o->end || len > o->end - pos) return 0;
    if (dst && ctr_stream.count && ctr_staged_member(o, pos, dst, len)) return 1;
    if (len > CTR_PAGE_SIZE) return 0;
    const size_t n = strlen(o->path);
    if (n >= sizeof(pages[0].path)) return 0;
    /* Leave sequential SDAT audio and other non-archive files alone. */
    int field=CTR_STRIDE_ACTIVE && ctr_field_reads.active && dst && len<=CTR_FIELD_MAX;
    CtrFieldRange request;
    if (pos + len > CTR_PAGE_SIZE || field) {
        int archive=0;
        if (n>=8) {
            const char *p=o->path+n-8;
            archive=!memcmp(p,"/a/",3) && p[4]=='/' && p[6]=='/' &&
                    (unsigned)(p[3]-'0')<=9 && (unsigned)(p[5]-'0')<=9 &&
                    (unsigned)(p[7]-'0')<=9;
        }
        if (!archive) {
            if (pos + len > CTR_PAGE_SIZE) return 0;
            field=0;
        }
    }
    if (field && ctr_field_find(o,n,pos,dst,len,&request)) return 1;

    const u32 tick = ++ctr_page_tick;
    u32 victim = 0;
    for (u32 i = 0; i < CTR_PAGE_COUNT; ++i) {
        CtrArchivePage *p = &pages[i];
        /* Check the full path even for equal-size files and reused FILEs.
         * The range check above already accounted for a short last page. */
        if (p->size == o->end && pos >= p->start &&
            pos - p->start <= CTR_PAGE_SIZE - len && !strcmp(p->path, o->path)) {
            if (dst) memcpy(dst, data[i] + (pos - p->start), len);
            if (field) ctr_field_keep(request,dst);
            p->age = tick;
            return (int)i+1;
        }
        if (!p->size || (pages[victim].size && tick - p->age > tick - pages[victim].age))
            victim = i;
    }

    /* A sector-aligned window can straddle a 4 KiB boundary. Fit the
     * entire request in one read even for an unaligned 4 KiB member. */
    u32 start = pos & ~511u;
    if (pos - start > CTR_PAGE_SIZE - len) start = pos;
    u32 bytes = o->end - start;
    if (bytes > CTR_PAGE_SIZE) bytes = CTR_PAGE_SIZE;
    CtrArchivePage *p = &pages[victim];
    p->size = 0;
    if ((!s->at_ok || s->at != start) && fseek(s->fp, (long)start, SEEK_SET)) {
        s->at_ok = 0;
        return 0;
    }
    if (fread(data[victim], 1, bytes, s->fp) != bytes) {
        /* Let FS_ReadFile retry exactly what the caller asked for. */
        s->at_ok = 0;
        clearerr(s->fp);
        return 0;
    }
    s->at = start + bytes;
    s->at_ok = 1;
    p->size = o->end;
    p->start = start;
    p->age = tick;
    memcpy(p->path, o->path, n+1);
    if (dst) memcpy(dst, data[victim] + (pos - start), len);
    if (field) ctr_field_keep(request,dst);
    return (int)victim+1;
}
