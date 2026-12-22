/* Independent SD reader. The worker owns all handles and scratch storage.
 * Once published the cache is immutable until the game has shut down.
 * A demand read never waits for the worker, even on the first encounter. */
#include "system/tempo.h"
#include <unistd.h>
enum { SPRINT_LIMIT=1092*1024, SPRINT_ARCHIVES=5, TEMPO_ARCHIVES=16, SPRINT_SPANS=16,
       MENU_LIMIT=358*1024, MENU_ARCHIVES=5, CALL_LIMIT=108*1024, CALL_ARCHIVES=2,
       ROOM_LIMIT=836*1024, ROOM_ARCHIVES=11 };
enum { SPRINT_MAIN, SPRINT_MENU, SPRINT_CALL, SPRINT_ROOM };
typedef struct {
    char path[96];
    unsigned size, count;
    struct { unsigned pos, len, offset; } span[SPRINT_SPANS];
} SprintArchive;
typedef struct {
    SprintArchive archive[TEMPO_ARCHIVES];
    unsigned used, planned, limit;
    unsigned char data[];
} SprintStore;
static SprintStore *sprint_ready, *sprint_menu_ready, *sprint_call_ready, *sprint_room_ready;
static SprintStore **const sprint_stores[]={
    &sprint_ready,&sprint_menu_ready,&sprint_call_ready,&sprint_room_ready
};
enum { SPRINT_STORES=sizeof sprint_stores/sizeof *sprint_stores };
static Thread sprint_thread;
static unsigned sprint_hits, sprint_bytes;
extern void ctr_menu_image_plan(void);
extern void ctr_menu_image_fill(void);
extern void ctr_menu_image_release(void);

static unsigned sprint_le(const unsigned char *p)
{
    return p[0] | ((unsigned)p[1]<<8) | ((unsigned)p[2]<<16) | ((unsigned)p[3]<<24);
}

#if defined(__3DS__) && defined(__arm__)
#define CTR_LAND_READER
#include "system/fsretry/land.inc"
#endif

static int sprint_copy_range(SprintStore *s,SprintArchive *a,FILE *fp,
                             unsigned pos,unsigned len)
{
    if (a->count==SPRINT_SPANS || !len || pos>a->size || len>a->size-pos ||
        len>s->limit-s->used || fseek(fp,(long)pos,SEEK_SET)) return 0;
    /* Small bursts let foreground opens and reads take the SD between
     * chunks. Never publish a partially read span. */
    for (unsigned i=0;i<len;) {
        unsigned n=len-i;
        if (n>32768) n=32768;
        if (fread(s->data+s->used+i,1,n,fp)!=n) return 0;
        i+=n;
    }
    a->span[a->count].pos=pos;
    a->span[a->count].len=len;
    a->span[a->count++].offset=s->used;
    s->used+=len;
    return 1;
}

static int sprint_archive(SprintStore *s,unsigned index,FILE *fp,int stage)
{
    const int menu=stage==SPRINT_MENU;
    SprintArchive *a=&s->archive[index];
    unsigned char head[32];
    if (fseek(fp,0,SEEK_END)) return 0;
    long size=ftell(fp);
    if (size<32 || size>0x7fffffffL || fseek(fp,0,SEEK_SET) ||
        fread(head,1,sizeof head,fp)!=sizeof head ||
        memcmp(head,"NARC",4) || sprint_le(head+8)!=(unsigned)size ||
        head[12]!=16 || head[13] || memcmp(head+16,"BTAF",4)) return 0;
    a->size=(unsigned)size;
    /* Keep the Party and Summary graphics, including the archive opened
     * on the first page flip. The SDK can use a memory window directly. */
    if (menu && (index<2 || index==4))
        return a->size<=168*1024 && sprint_copy_range(s,a,fp,0,a->size);
    /* Keep the entire common archive, including both large font banks. */
    if (stage==SPRINT_MAIN && !index)
        return a->size<=640*1024 && sprint_copy_range(s,a,fp,0,a->size);
    /* Small pause, trainer and battle UI archives share the remaining
     * space. Always give the original five archives first priority. */
    if (stage!=SPRINT_ROOM && index>=SPRINT_ARCHIVES)
        return a->size<=68*1024 && sprint_copy_range(s,a,fp,0,a->size);
    /* Entering any room rereads most of the material archive in some
     * thirty small pieces, each a separate SD access. */
    if (stage==SPRINT_ROOM && index<2)
        return a->size<=512*1024 && sprint_copy_range(s,a,fp,0,a->size);
    unsigned fat=sprint_le(head+20), count=head[24]+256u*head[25];
    if (fat<12+8*count || fat>120*1024 || fat>a->size-32) return 0;
    if (fseek(fp,16+fat,SEEK_SET) || fread(head,1,8,fp)!=8 ||
        memcmp(head,"BTNF",4)) return 0;
    unsigned names=sprint_le(head+4);
    if (names<8 || names>4096 || names>a->size-24-fat) return 0;
    unsigned base=24+fat+names;
    const unsigned char *dir=s->data+s->used;
    if (!sprint_copy_range(s,a,fp,0,base) || memcmp(dir+base-8,"GMIF",4)) return 0;
    /* The large sprite archives benefit from their directories for every
     * party. Leave species-specific data to the normal demand cache. */
    if (stage==SPRINT_MAIN && (index==2 || index==3)) return 1;
    if (stage==SPRINT_ROOM) {
        /* The everyday people of archive 049, then directories alone:
         * each room reads one or two large members of the others. */
        if (index>2) return 1;
        if (count<=42) return 0;
        unsigned start=sprint_le(dir+28+8*4),end=sprint_le(dir+32+8*42);
        return start<end && end<=a->size-base && end-start<=208*1024 &&
               sprint_copy_range(s,a,fp,base+start,end-start);
    }
    /* Common battle text and effect sets. Derive starts and lengths from
     * this archive, capping the prefixes of large message banks. */
    static const unsigned short text[][3]={
        {12,13,24},{14,14,20},{15,20,32},{53,53,8},{54,54,8},
        {70,70,20},{182,182,8},{184,184,4},{203,204,20},{233,233,4}
    };
    /* Menu text covers locations, party labels, Summary, ribbons,
     * abilities and the move description index. In the icon file
     * cache only shared palettes, cells and
     * animations. The game chooses the species at runtime. */
    static const unsigned short labels[][3]={
        {89,92,8},{157,158,10},{170,170,12},{183,183,15},{188,188,9},{202,202,8}
    };
    static const unsigned short icons[][3]={{0,6,4}}, effects[][3]={{0,31,24}};
    /* Xtransceiver graphics. The frame banks are much larger than this
     * budget. Keep shared palettes, layouts, interface and caller sprites,
     * leaving animated portrait and backdrop frames to the demand ring. */
    static const unsigned short callers[][3]={{0,5,12},{18,23,4},{37,68,21}};
    static const unsigned short display[][3]={
        {0,8,21},{11,11,33},{13,14,5},{20,22,5},{24,24,7}
    };
    const unsigned short (*groups)[3]=menu ? (index==2 ? labels : icons)
                                           : (index==1 ? text : effects);
    unsigned runs=groups==labels ? sizeof labels/sizeof labels[0] :
                  groups==text ? sizeof text/sizeof text[0] : 1;
    if (stage==SPRINT_CALL) {
        groups=index ? display : callers;
        runs=index ? sizeof display/sizeof display[0] : sizeof callers/sizeof callers[0];
    }
    for (unsigned i=0;i<runs;++i) {
        unsigned lo=groups[i][0],hi=groups[i][1],cap=groups[i][2]*1024;
        if (hi>=count) return 0;
        unsigned start=sprint_le(dir+28+8*lo),end=sprint_le(dir+32+8*hi);
        if (start>=end || end>a->size-base ||
            !sprint_copy_range(s,a,fp,base+start,end-start<cap ? end-start : cap)) return 0;
    }
    return 1;
}

static SprintStore *sprint_store(const char *root,const char *const *files,
                                 unsigned count,unsigned limit)
{
    SprintStore *s=malloc(sizeof *s+limit);
    if (!s) return NULL;
    memset(s,0,sizeof *s);
    s->planned=count;
    s->limit=limit;
    for (unsigned i=0;i<count;++i) {
        SprintArchive *a=&s->archive[i];
        int n=snprintf(a->path,sizeof a->path,"%s/a/%s",root,files[i]);
        if (n<=0 || (size_t)n>=sizeof a->path) { free(s); return NULL; }
    }
    return s;
}

static void sprint_fill(SprintStore *s, SprintStore **ready, int stage)
{
    for (unsigned i=0;i<s->planned;++i) {
        SprintArchive *a=&s->archive[i];
        FILE *fp=fopen(a->path,"rb");
        if (!fp) continue;
        unsigned before=s->used;
        if (!sprint_archive(s,i,fp,stage)) {
            s->used=before;
            a->count=0;
        }
        fclose(fp);
    }
    if (!s->used) free(s);
    else __atomic_store_n(ready,s,__ATOMIC_RELEASE);
}

/* The game thread supplies a copy of the root before creating the sole
 * reader. It can use the original common/battle cache as soon as that's
 * ready, even on a slow SD card or if the optional menu stage fails. */
static char sprint_menu_root[96];
static void sprint_worker(void *arg)
{
    sprint_fill(arg,&sprint_ready,SPRINT_MAIN);
    if (!sprint_menu_root[0]) return;
    static const char *const room[ROOM_ARCHIVES]={
        "0/7/5","1/3/0","0/4/9","2/2/9","1/7/6","0/1/4","0/6/9","2/3/0","1/7/7","0/3/0","0/0/8"
    };
    SprintStore *r=access("oldrooms",R_OK) ?
        sprint_store(sprint_menu_root,room,ROOM_ARCHIVES,ROOM_LIMIT) : NULL;
    if (r) sprint_fill(r,&sprint_room_ready,SPRINT_ROOM);
    ctr_menu_image_fill();
    static const char *const menu[MENU_ARCHIVES]={"0/7/6","0/7/8","0/0/2","0/0/7","0/2/1"};
    SprintStore *s=sprint_store(sprint_menu_root,menu,MENU_ARCHIVES,MENU_LIMIT);
    if (s) {
        sprint_fill(s,&sprint_menu_ready,SPRINT_MENU);
        /* Publish menus first. Optional span-only storage can fail or
         * still be loading without affecting the first two stores. */
        static const char *const calls[CALL_ARCHIVES]={"1/3/1","1/7/2"};
        s=sprint_store(sprint_menu_root,calls,CALL_ARCHIVES,CALL_LIMIT);
        if (s) sprint_fill(s,&sprint_call_ready,SPRINT_CALL);
    }
#ifdef CTR_LAND_READER
    land_worker();
#endif
}

static void sprint_stop(void)
{
    if (!sprint_thread) return;
#ifdef CTR_LAND_READER
    land_stop();
#endif
    threadJoin(sprint_thread,U64_MAX);
#ifdef CTR_LAND_READER
    free(land.slot);
    memset(&land,0,sizeof land);
#endif
    threadFree(sprint_thread);
    sprint_thread=NULL;
    for (unsigned i=0;i<SPRINT_STORES;++i)
        free(__atomic_exchange_n(sprint_stores[i],NULL,__ATOMIC_ACQ_REL));
    ctr_menu_image_release();
}

void ctr_sprint_start(const char *root)
{
    static const char *const files[TEMPO_ARCHIVES]={
        "0/2/3","0/0/2","0/0/4","0/0/6","0/2/5",
        "0/7/1","0/5/0","0/9/0","0/9/1","0/9/2","0/9/3","1/1/7","1/5/2",
        "0/9/9","1/0/0","0/0/5"
    };
    if (sprint_thread || !root || !*root) return;
    unsigned count=CTR_TEMPO_ACTIVE ? TEMPO_ARCHIVES : SPRINT_ARCHIVES;
    SprintStore *s=sprint_store(root,files,count,SPRINT_LIMIT);
    if (!s) return;
    sprint_menu_root[0]=0;
    if (count==TEMPO_ARCHIVES) {
        /* The complete root plus a suffix fit in a path above. */
        strcpy(sprint_menu_root,root);
#ifdef CTR_LAND_READER
        land_init(root);
#endif
        ctr_menu_image_plan();
    }
    sprint_thread=threadCreate(sprint_worker,s,24576,0x31,0,false);
    if (!sprint_thread) {
#ifdef CTR_LAND_READER
        land.active=0;
#endif
        free(s);
    }
    else if (atexit(sprint_stop)) sprint_stop();
}

const unsigned char *ctr_sprint_whole(const char *path,unsigned *size)
{
    for (unsigned k=0;k<SPRINT_STORES;++k) {
        const SprintStore *s=__atomic_load_n(sprint_stores[k],__ATOMIC_ACQUIRE);
        if (!s) continue;
        for (unsigned i=0;i<s->planned;++i) {
            const SprintArchive *a=&s->archive[i];
            if (a->count!=1 || a->span[0].len!=a->size || strcmp(a->path,path)) continue;
            *size=a->size;
            return s->data+a->span[0].offset;
        }
    }
    return NULL;
}

void ctr_sprint_memory_hit(const unsigned char *data,unsigned len)
{
    for (unsigned k=0;k<SPRINT_STORES;++k) {
        const SprintStore *s=__atomic_load_n(sprint_stores[k],__ATOMIC_ACQUIRE);
        if (s && (uintptr_t)data-(uintptr_t)s->data<s->used) {
            ++sprint_hits;
            sprint_bytes+=len;
            return;
        }
    }
}

static int sprint_span(const SprintStore *s,const char *path,unsigned size,
                       unsigned pos,void *dst,unsigned len)
{
    if (!s || !dst || !len) return 0;
    for (unsigned i=0;i<s->planned;++i) {
        const SprintArchive *a=&s->archive[i];
        if (!a->count || size!=a->size || strcmp(path,a->path)) continue;
        for (unsigned j=0;j<a->count;++j) {
            unsigned n=a->span[j].len, p=a->span[j].pos;
            if (pos<p || len>n || pos-p>n-len) continue;
            memcpy(dst,s->data+a->span[j].offset+(pos-p),len);
            ++sprint_hits;
            sprint_bytes+=len;
            return 1;
        }
        break;
    }
    return 0;
}

int ctr_sprint_span(const char *path,unsigned size,unsigned pos,void *dst,unsigned len)
{
#ifdef CTR_LAND_READER
    if (land_span(path,size,pos,dst,len)) return 1;
#endif
    for (unsigned k=0;k<SPRINT_STORES;++k)
        if (sprint_span(__atomic_load_n(sprint_stores[k],__ATOMIC_ACQUIRE),path,size,pos,dst,len)) return 1;
    return 0;
}

static void sprint_io_stats(unsigned *ready,unsigned *hits,unsigned *bytes)
{
    *ready=0;
    for (unsigned k=0;k<SPRINT_STORES;++k) {
        const SprintStore *s=__atomic_load_n(sprint_stores[k],__ATOMIC_ACQUIRE);
        if (s) *ready+=s->used;
    }
    *hits=sprint_hits;
    *bytes=sprint_bytes;
    sprint_hits=sprint_bytes=0;
}
