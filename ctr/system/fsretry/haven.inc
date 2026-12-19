/* Common battle files on the supplied English data layout. Stage once at
 * boot, while no encounter is running. Never hold a FILE or game pointer.
 * Memory-backed slots may borrow whole images for the program's lifetime. */
#include "system/haven.h"
enum { HAVEN_HEADER=4096, HAVEN_GRAPHICS=288*1024, HAVEN_SMALL=336*1024 };
static const u8 haven_members[][2]={
    {0x20,0x23}, {0x58,0x5d}, {0x68,0x68}, {0x6e,0x6e},
    {0x71,0x7c}, {0xa2,0xbc}, {0xc1,0xc2}, {0xd5,0xdd}
};
enum { HAVEN_RANGES=1+sizeof haven_members/sizeof haven_members[0] };
typedef struct {
    u32 start, length, offset;
} HavenRange;
typedef struct {
    char path[96];
    u8 *data;
    u32 size;
} HavenFile;
static struct {
    HavenFile graphics, whole[7];
    HavenRange ranges[HAVEN_RANGES];
    unsigned staged, bytes, hits, served;
    int attempted;
} haven;

void ctr_haven_stats(unsigned *staged,unsigned *bytes,unsigned *hits,unsigned *served)
{
    *staged=haven.staged;
    *bytes=haven.bytes;
    *hits=haven.hits;
    *served=haven.served;
    haven.staged=haven.bytes=haven.hits=haven.served=0;
}

static int haven_narc(const u8 *p, u32 size)
{
    return size>=32 && !memcmp(p,"NARC",4) && bw_rd32(p+8)==size &&
           bw_rd16(p+12)==16 && !memcmp(p+16,"BTAF",4);
}

/* Resolve inclusive member ranges from this archive's directory. Store the
 * header and eight contiguous byte runs. The last run can end at EOF. */
static u32 haven_graphics_read(FILE *fp,u8 *p,u32 size)
{
    if (size<HAVEN_HEADER || fread(p,1,HAVEN_HEADER,fp)!=HAVEN_HEADER ||
        !haven_narc(p,size)) return 0;
    u32 fat=bw_rd32(p+20), count=bw_rd16(p+24);
    if (fat>HAVEN_HEADER-32 || count<=0xdd || fat<12+8*count ||
        memcmp(p+16+fat,"BTNF",4)) return 0;
    u32 names=bw_rd32(p+20+fat);
    if (names<8 || names>HAVEN_HEADER-24-fat || memcmp(p+16+fat+names,"GMIF",4))
        return 0;
    u32 base=24+fat+names, used=HAVEN_HEADER;
    haven.ranges[0]=(HavenRange){0,HAVEN_HEADER,0};
    for (unsigned i=1;i<HAVEN_RANGES;++i) {
        const u8 *span=haven_members[i-1];
        u32 lo=bw_rd32(p+28+span[0]*8), hi=bw_rd32(p+32+span[1]*8);
        if (lo>=hi || hi>size-base || hi-lo>HAVEN_GRAPHICS-used) return 0;
        haven.ranges[i]=(HavenRange){base+lo,hi-lo,used};
        used+=hi-lo;
    }
    for (unsigned i=1;i<HAVEN_RANGES;++i) {
        const HavenRange *r=&haven.ranges[i];
        if (fseek(fp,(long)r->start,SEEK_SET) ||
            fread(p+r->offset,1,r->length,fp)!=r->length) return 0;
    }
    return used;
}

static u32 haven_stage(const char *root,const char *suffix,HavenFile *dst,u32 budget)
{
    int n=snprintf(dst->path,sizeof dst->path,"%s/a/%s",root,suffix);
    if (n<=0 || (size_t)n>=sizeof dst->path || !kept_may(dst->path)) return 0;
    FILE *fp=fopen(dst->path,"rb");
    if (!fp) return 0;
    long end=fseek(fp,0,SEEK_END) ? -1 : ftell(fp);
    int gfx=dst==&haven.graphics;
    u32 used=0;
    u8 *p=NULL;
    if (end>=32 && end<=0x7fffffffL && (gfx || (end<=75*1024 && (u32)end<=budget))
        && !fseek(fp,0,SEEK_SET)) {
        p=malloc(gfx ? HAVEN_GRAPHICS : (u32)end);
        if (p && gfx) used=haven_graphics_read(fp,p,(u32)end);
        else if (p && fread(p,1,(size_t)end,fp)==(size_t)end && haven_narc(p,(u32)end))
            used=(u32)end;
    }
    fclose(fp);
    if (!used) {
        free(p);
        return 0;
    }
    dst->size=(u32)end;
    dst->data=p;
    haven.staged+=gfx ? HAVEN_RANGES : 1;
    haven.bytes+=used;
    return used;
}

static void haven_start(void)
{
    static const char *const files[]={
        "0/1/9","1/7/1","0/6/1","0/8/3","0/6/7","0/7/3","0/1/6"
    };
    _Static_assert(sizeof files/sizeof files[0]==sizeof haven.whole/sizeof haven.whole[0],
                   "Haven file count");
    if (!CTR_HAVEN_ACTIVE || haven.attempted) return;
    haven.attempted=1;
    const char *root=bw_data_root();
    if (!root || !*root) return;
    int saved=errno;
#if defined(__3DS__) && defined(__arm__)
    unsigned long long start=ctr_collect ? bw_clock_ns() : 0;
#endif
    haven_stage(root,"0/1/1",&haven.graphics,HAVEN_GRAPHICS);
    u32 left=HAVEN_SMALL;
    for (unsigned i=0;i<sizeof files/sizeof files[0];++i)
        left-=haven_stage(root,files[i],&haven.whole[i],left);
#if defined(__3DS__) && defined(__arm__)
    if (start) ctr_event("haven startup ms",
                         (unsigned)((bw_clock_ns()-start+500000ull)/1000000ull),haven.bytes);
#endif
    errno=saved;
}

/* Only open_window's immutable host path can hit. Merged images, mod
 * replacements and caller-supplied memory retain their existing priority. */
static const u8 *haven_whole(const char *path,u32 *size)
{
    if (!CTR_HAVEN_ACTIVE || !haven.attempted) return NULL;
    for (unsigned i=0;i<sizeof haven.whole/sizeof haven.whole[0];++i) {
        const HavenFile *f=&haven.whole[i];
        if (f->data && !strcmp(path,f->path)) {
            *size=f->size;
            return f->data;
        }
    }
    return NULL;
}

static void haven_memory_hit(const u8 *data,u32 len)
{
    if (!CTR_HAVEN_ACTIVE || !haven.attempted || !data) return;
    for (unsigned i=0;i<sizeof haven.whole/sizeof haven.whole[0];++i)
        if (data==haven.whole[i].data) {
            ++haven.hits;
            haven.served+=len;
            return;
        }
}

/* Never mix a partial hit with an SDK demand read. Leave the physical
 * file position and destination untouched on every miss. */
static int haven_read(const BwFsSlot *s,u32 pos,void *dst,u32 len)
{
    const HavenFile *f=&haven.graphics;
    if (!CTR_HAVEN_ACTIVE || !f->data || !dst || pos>f->size || len>f->size-pos)
        return 0;
    for (unsigned i=0;i<OPEN_MAX_IDLE;++i) {
        const OpenFile *o=&g_open[i];
        if (o->fp!=s->fp) continue;
        if (!o->busy || o->end!=f->size || strcmp(o->path,f->path)) return 0;
        for (unsigned j=0;j<HAVEN_RANGES;++j) {
            const HavenRange *r=&haven.ranges[j];
            if (pos>=r->start && len<=r->length && pos-r->start<=r->length-len) {
                memcpy(dst,f->data+r->offset+(pos-r->start),len);
                ++haven.hits;
                haven.served+=len;
                return 1;
            }
        }
        break;
    }
    return 0;
}

static int haven_has_graphics(void)
{
    const char *root=bw_data_root();
    if (!CTR_HAVEN_ACTIVE || !haven.graphics.data || !root) return 0;
    size_t n=strlen(root);
    return n+sizeof("/a/0/1/1")<=sizeof haven.graphics.path &&
           !strncmp(haven.graphics.path,root,n) && !strcmp(haven.graphics.path+n,"/a/0/1/1");
}
