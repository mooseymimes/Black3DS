/* Field models and sprites larger than the small-range cache are often
 * requested again immediately after a battle. Keep separate FIFO bytes
 * so that these larger reads cannot displace hundreds of small requests.
 * Only the game token can issue reads. No stream or game pointer survives
 * a read, and a hit leaves the underlying stream position unchanged. */
#include "system/brook.h"
enum { CTR_BROOK_MAX=20*1024, CTR_BROOK_BYTES=254*1024, CTR_BROOK_SLOTS=84 };
/* The field trace repeats one large range each from 014, 176 and 229 on
 * return. Give each its own slice so one different map cannot push the
 * others out of the cache. Sizes are ceilings, never read hints. */
enum { CTR_LAND_014=0, CTR_LAND_176=40*1024, CTR_LAND_229=102*1024,
       CTR_LAND_BYTES=248*1024 };
static int ctr_land_slot(u16 archive,u32 len,u32 *offset)
{
    if (archive==14 && len<=CTR_LAND_176-CTR_LAND_014) {
        *offset=CTR_LAND_014;
        return 0;
    }
    if (archive==176 && len<=CTR_LAND_229-CTR_LAND_176) {
        *offset=CTR_LAND_176;
        return 1;
    }
    if (archive==229 && len<=CTR_LAND_BYTES-CTR_LAND_229) {
        *offset=CTR_LAND_229;
        return 2;
    }
    return -1;
}
typedef struct {
    CtrFieldRange range[CTR_BROOK_SLOTS];
    CtrFieldRange land[3];
    u8 *land_bytes;
    char prefix[80];
    u32 first, count, next, used, hits, served;
    u8 bytes[CTR_BROOK_BYTES];
} CtrBrookField;
_Static_assert(sizeof(CtrBrookField)<=256*1024, "field archive budget");
static CtrBrookField *ctr_brook_field;

void ctr_brook_field_stats(unsigned *hits,unsigned *bytes)
{
    CtrBrookField *c=ctr_brook_field;
    *hits=c ? c->hits : 0;
    *bytes=c ? c->served : 0;
    if (c) c->hits=c->served=0;
}

/* A nonzero request length asks FS_ReadFile to retain a complete result.
 * The stream must belong to the immutable data-root pool. Memory files,
 * untracked descriptors, sound streams and modified archives bypass us. */
static int ctr_brook_field_read(const BwFsSlot *s, u32 pos, void *dst, u32 len,
                                CtrFieldRange *request)
{
    static int unavailable,land_unavailable;
    if (!CTR_BROOK_ACTIVE || !ctr_field_reads.active || len<=CTR_FIELD_MAX ||
        len>CTR_LAND_BYTES-CTR_LAND_229 || !dst || unavailable) return 0;
    const OpenFile *o=NULL;
    for (u32 i=0;i<OPEN_MAX_IDLE;++i) {
        if (g_open[i].fp==s->fp && g_open[i].busy) {
            o=&g_open[i];
            break;
        }
    }
    if (!o || pos>o->end || len>o->end-pos) return 0;
    size_t n=strlen(o->path);
    CtrBrookField *c=ctr_brook_field;
    if (n<=8 || n-8>=sizeof c->prefix) return 0;
    const char *p=o->path+n-8;
    if (memcmp(p,"/a/",3) || p[4]!='/' || p[6]!='/' ||
        (unsigned)(p[3]-'0')>9 || (unsigned)(p[5]-'0')>9 ||
        (unsigned)(p[7]-'0')>9) return 0;
    const u16 id=(u16)(100*(p[3]-'0')+10*(p[5]-'0')+(p[7]-'0'));
    u32 offset=0;
    int slot=-1;
    if (len>CTR_BROOK_MAX) {
        if (land_unavailable || (slot=ctr_land_slot(id,len,&offset))<0) return 0;
        const char *root=bw_data_root();
        if (!root || strlen(root)!=n-8 || memcmp(root,o->path,n-8)) return 0;
    }
    if (!c) {
        int saved=errno;
        c=malloc(sizeof *c);
        errno=saved;
        if (!c) {
            unavailable=1;
            return 0;
        }
        /* No need to clear the full allocation on the first field load. */
        c->prefix[0]=0;
        c->land_bytes=NULL;
        c->hits=c->served=0;
        ctr_brook_field=c;
    }
    if (strncmp(c->prefix,o->path,n-8) || c->prefix[n-8]) {
        memcpy(c->prefix,o->path,n-8);
        c->prefix[n-8]=0;
        c->first=c->count=c->next=c->used=0;
        memset(c->land,0,sizeof c->land);
    }
    if (slot>=0) {
        if (!c->land_bytes) {
            int saved=errno;
            c->land_bytes=malloc(CTR_LAND_BYTES);
            errno=saved;
            if (!c->land_bytes) {
                land_unavailable=1;
                return 0;
            }
        }
        const CtrFieldRange *r=&c->land[slot];
        if (r->start==pos && r->length==len && r->size==o->end) {
            memcpy(dst,c->land_bytes+offset,len);
            ++c->hits;
            c->served+=len;
            return 1;
        }
        *request=(CtrFieldRange){o->end,pos,offset,id,len};
        return 0;
    }
    for (u32 j=0,i=c->first;j<c->count;++j) {
        const CtrFieldRange *r=&c->range[i];
        if (r->archive==id && r->start==pos && r->length==len && r->size==o->end) {
            u32 first=CTR_BROOK_BYTES-r->offset;
            if (first>len) first=len;
            memcpy(dst,c->bytes+r->offset,first);
            if (first<len) memcpy((u8 *)dst+first,c->bytes,len-first);
            ++c->hits;
            c->served+=len;
            return 1;
        }
        if (++i==CTR_BROOK_SLOTS) i=0;
    }
    *request=(CtrFieldRange){o->end,pos,0,id,(u16)len};
    return 0;
}

static void ctr_brook_field_keep(CtrFieldRange request, const void *src)
{
    CtrBrookField *c=ctr_brook_field;
    u32 n=request.length;
    if (n>CTR_BROOK_MAX) {
        /* The caller only publishes after a complete, successful read. */
        int slot=ctr_land_slot(request.archive,n,&request.offset);
        if (slot>=0) {
            memcpy(c->land_bytes+request.offset,src,n);
            c->land[slot]=request;
        }
        return;
    }
    while (c->count==CTR_BROOK_SLOTS || c->used+n>CTR_BROOK_BYTES) {
        c->used-=c->range[c->first].length;
        if (++c->first==CTR_BROOK_SLOTS) c->first=0;
        --c->count;
    }
    request.offset=c->next;
    u32 first=CTR_BROOK_BYTES-c->next;
    if (first>n) first=n;
    memcpy(c->bytes+c->next,src,first);
    if (first<n) memcpy(c->bytes,(const u8 *)src+first,n-first);
    u32 i=c->first+c->count++;
    if (i>=CTR_BROOK_SLOTS) i-=CTR_BROOK_SLOTS;
    c->range[i]=request;
    c->used+=n;
    c->next+=n;
    if (c->next>=CTR_BROOK_BYTES) c->next-=CTR_BROOK_BYTES;
}
