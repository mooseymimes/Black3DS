/* Field models and sprites larger than the small-range cache are often
 * requested again immediately after a battle. Keep separate FIFO bytes
 * so that these larger reads cannot displace hundreds of small requests.
 * Only the game token can issue reads. No stream or game pointer survives
 * a read, and a hit leaves the underlying stream position unchanged. */
#include "system/brook.h"
enum { CTR_BROOK_MAX=20*1024, CTR_BROOK_BYTES=254*1024, CTR_BROOK_SLOTS=84 };
/* Xtransceiver alternates between two frames per portrait and backdrop.
 * The existing byte ring can retain four portraits plus one backdrop. */
enum { CTR_CALL_FRAME=24640 };
_Static_assert(10*CTR_CALL_FRAME<=CTR_BROOK_BYTES,"Xtransceiver animation set");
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
/* Four map members are requested together on a field return. Keep
 * only exact reads of the immutable 008 archive. The separate LRU is
 * ordered newest first. Promoting a hit moves metadata, never bytes. */
enum { CTR_MAP_MEMBER_MAX=40*1024, CTR_MAP_MEMBERS=4 };
typedef struct {
    CtrFieldRange range[CTR_BROOK_SLOTS];
    CtrFieldRange maps[CTR_MAP_MEMBERS];
    u8 *map_bytes;
    u32 map_count;
    CtrFieldRange land[3];
    u8 *land_bytes;
    char prefix[80];
    u32 first, count, next, used, hits, served;
    u8 bytes[CTR_BROOK_BYTES];
} CtrBrookField;
_Static_assert(sizeof(CtrBrookField)<=256*1024, "field archive budget");
static CtrBrookField *ctr_brook_field;

static void ctr_brook_map_promote(CtrBrookField *c,CtrFieldRange r,u32 index)
{
    if (index) memmove(c->maps+1,c->maps,index*sizeof *c->maps);
    c->maps[0]=r;
}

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
    static int unavailable,land_unavailable,map_unavailable;
    /* Calls unload the field first. Outside the field only admit a
     * frame-sized read, then require archive 131 and the exact data root. */
    if (!CTR_BROOK_ACTIVE || (!ctr_field_reads.active && len!=CTR_CALL_FRAME) ||
        len<=CTR_FIELD_MAX ||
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
    const int map=id==8 && len>CTR_BROOK_MAX;
    const int call=id==131 && len==CTR_CALL_FRAME;
    if (!ctr_field_reads.active && !call) return 0;
    if (len>CTR_BROOK_MAX) {
        if (map) {
            if (map_unavailable || len>CTR_MAP_MEMBER_MAX) return 0;
        } else if (!call && (land_unavailable || (slot=ctr_land_slot(id,len,&offset))<0)) return 0;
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
        c->map_bytes=NULL;
        c->hits=c->served=0;
        ctr_brook_field=c;
    }
    if (strncmp(c->prefix,o->path,n-8) || c->prefix[n-8]) {
        memcpy(c->prefix,o->path,n-8);
        c->prefix[n-8]=0;
        c->first=c->count=c->next=c->used=c->map_count=0;
        memset(c->land,0,sizeof c->land);
    }
    if (map) {
        if (!c->map_bytes) {
            int saved=errno;
            c->map_bytes=malloc(CTR_MAP_MEMBERS*CTR_MAP_MEMBER_MAX);
            errno=saved;
            if (!c->map_bytes) {
                map_unavailable=1;
                return 0;
            }
        }
        for (u32 i=0;i<c->map_count;++i) {
            const CtrFieldRange r=c->maps[i];
            if (r.start!=pos || r.length!=len || r.size!=o->end) continue;
            memcpy(dst,c->map_bytes+r.offset,len);
            if (i) ctr_brook_map_promote(c,r,i);
            ++c->hits;
            c->served+=len;
            return 1;
        }
        *request=(CtrFieldRange){o->end,pos,0,id,len};
        return 0;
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
    if (n>CTR_BROOK_MAX && !(request.archive==131 && n==CTR_CALL_FRAME)) {
        /* The caller only publishes after a complete, successful read.
         * A short read cannot evict a previously successful map range. */
        if (request.archive==8) {
            if (c->map_count<CTR_MAP_MEMBERS)
                request.offset=c->map_count++*CTR_MAP_MEMBER_MAX;
            else
                request.offset=c->maps[CTR_MAP_MEMBERS-1].offset;
            memcpy(c->map_bytes+request.offset,src,n);
            ctr_brook_map_promote(c,request,c->map_count-1);
            return;
        }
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
