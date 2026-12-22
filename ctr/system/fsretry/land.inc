/* Archive 008 contains the map blocks. The foreground sends only member
 * IDs, never pointers into streaming memory. The existing startup reader
 * sleeps between batches. It never holds a lock or a stream while idle. */
enum { LAND_SLOTS=4, LAND_REQUESTS=8, LAND_LIMIT=48*1024 };
/* Archive 008 has 649 members. Larger indexes keep the per-entry path. */
enum { LAND_DIRECTORY=768 };
typedef struct {
    unsigned id,offset,bytes;
    unsigned char data[LAND_LIMIT];
} LandSlot;
static struct {
    LightLock lock;
    LightEvent event;
    unsigned request[LAND_REQUESTS],count,busy,next,size;
    unsigned stop,hints,hits,served,loaded,disabled;
    int active;
    LandSlot *slot;
    char path[96];
    unsigned members,base;
    unsigned char directory[28+LAND_DIRECTORY*8];
} land;

static void land_init(const char *root)
{
    int n=snprintf(land.path,sizeof land.path,"%s/a/0/0/8",root);
    if (n<=0 || (size_t)n>=sizeof land.path) return;
    LightLock_Init(&land.lock);
    LightEvent_Init(&land.event,RESET_ONESHOT);
    land.active=1;
}

/* Opportunistic requests. Work is dropped when the queue is full or
 * another thread is committing a slot. Demand reads have an SD fallback. */
void ctr_land_hint(unsigned member)
{
    if (!land.active || member>=65535 || LightLock_TryLock(&land.lock)) return;
    unsigned key=member+1,queue=land.count;
    int add=!land.disabled && queue<LAND_REQUESTS && land.busy!=key;
    for (unsigned i=0;add && i<queue;++i) if (land.request[i]==key) add=0;
    if (land.slot) for (unsigned i=0;add && i<LAND_SLOTS;++i)
        if (land.slot[i].id==key) add=0;
    if (add) {
        land.request[land.count++]=key;
        ++land.hints;
    }
    LightLock_Unlock(&land.lock);
    if (add) LightEvent_Signal(&land.event);
}

static int land_span(const char *path,unsigned size,unsigned pos,void *dst,unsigned len)
{
    if (!land.active || !dst || !len || len>LAND_LIMIT ||
        strcmp(path,land.path) || LightLock_TryLock(&land.lock)) return 0;
    int ok=0;
    if (land.members && land.size==size && pos<28+land.members*8 &&
        len<=28+land.members*8-pos) {
        memcpy(dst,land.directory+pos,len);
        ok=1;
    } else if (land.slot && land.size==size) for (unsigned i=0;i<LAND_SLOTS;++i) {
        const LandSlot *r=&land.slot[i];
        if (!r->id || pos<r->offset || r->bytes<len || pos-r->offset>r->bytes-len) continue;
        memcpy(dst,r->data+(pos-r->offset),len);
        ok=1;
        break;
    }
    if (ok) {
        ++land.hits;
        land.served+=len;
    }
    LightLock_Unlock(&land.lock);
    return ok;
}

/* Only the worker writes directory bytes. Publish them under the same
 * lock as the member data, once the complete immutable FAT has arrived.
 * Never hold the lock during a seek or read. */
static int land_directory(FILE *fp,unsigned n,unsigned member,unsigned *base,unsigned char *entry)
{
    unsigned char h[32];
    if (land.slot && land.size!=n) {
        LightLock_Lock(&land.lock);
        land.members=0;
        for (unsigned i=0;i<LAND_SLOTS;++i) land.slot[i].id=0;
        land.size=n;
        LightLock_Unlock(&land.lock);
    }
    if (land.members) {
        if (member>=land.members) return 0;
        *base=land.base;
        memcpy(entry,land.directory+28+member*8,8);
        return 1;
    }
    if (fseek(fp,0,SEEK_SET) ||
        fread(h,1,32,fp)!=32 || memcmp(h,"NARC",4) || sprint_le(h+8)!=n ||
        h[12]!=16 || h[13] || memcmp(h+16,"BTAF",4)) return 0;
    unsigned fat=sprint_le(h+20),count=h[24]+256u*h[25];
    if (member>=count || fat<12+count*8 || fat>(unsigned)n-32 ||
        fseek(fp,16+fat,SEEK_SET) || fread(h,1,8,fp)!=8 || memcmp(h,"BTNF",4)) return 0;
    unsigned names=sprint_le(h+4);
    if (names<8 || names>(unsigned)n-24-fat) return 0;
    *base=24+fat+names;
    if (fseek(fp,*base-8,SEEK_SET) || fread(h,1,8,fp)!=8 ||
        memcmp(h,"GMIF",4) || sprint_le(h+4)!=n-*base+8) return 0;
    if (land.slot && count<=LAND_DIRECTORY) {
        unsigned bytes=28+count*8;
        if (!fseek(fp,0,SEEK_SET) && fread(land.directory,1,bytes,fp)==bytes) {
            LightLock_Lock(&land.lock);
            land.base=*base;
            land.members=count;
            LightLock_Unlock(&land.lock);
            memcpy(entry,land.directory+28+member*8,8);
            return 1;
        }
        clearerr(fp);
    }
    return !fseek(fp,28+member*8,SEEK_SET) && fread(entry,1,8,fp)==8;
}

/* Validate each requested entry even when the directory is already hot. */
static int land_range(FILE *fp,unsigned member,unsigned *size,unsigned *pos,unsigned *len)
{
    unsigned char h[8];
    unsigned base;
    if (fseek(fp,0,SEEK_END)) return 0;
    long n=ftell(fp);
    if (n<64 || n>0x7fffffffL || !land_directory(fp,(unsigned)n,member,&base,h)) return 0;
    unsigned a=sprint_le(h),b=sprint_le(h+4);
    if (a>=b || b>(unsigned)n-base || b-a>LAND_LIMIT) return 0;
    *size=(unsigned)n;
    *pos=base+a;
    *len=b-a;
    return 1;
}

static int land_stopping(void)
{
    return __atomic_load_n(&land.stop,__ATOMIC_ACQUIRE)!=0;
}

static void land_load(FILE *fp,unsigned key)
{
    unsigned size,pos,len;
    if (!land_range(fp,key-1,&size,&pos,&len) || fseek(fp,pos,SEEK_SET)) return;
    LightLock_Lock(&land.lock);
    LandSlot *r=&land.slot[land.next++%LAND_SLOTS];
    r->id=0; /* No reader can consume this slot until publication. */
    LightLock_Unlock(&land.lock);
    for (unsigned i=0;i<len;) {
        unsigned n=len-i;
        if (n>16384) n=16384;
        if (land_stopping() || fread(r->data+i,1,n,fp)!=n) return;
        i+=n;
    }
    LightLock_Lock(&land.lock);
    r->offset=pos;
    r->bytes=len;
    r->id=key;
    __atomic_fetch_add(&land.loaded,1,__ATOMIC_RELAXED);
    LightLock_Unlock(&land.lock);
}

static void land_worker(void)
{
    if (!land.active) return;
    while (!land_stopping()) {
        LightEvent_Wait(&land.event);
        FILE *fp=NULL;
        while (!land_stopping()) {
            LightLock_Lock(&land.lock);
            if (!land.count) { LightLock_Unlock(&land.lock); break; }
            unsigned key=land.busy=land.request[0];
            --land.count;
            memmove(land.request,land.request+1,land.count*sizeof(unsigned));
            LightLock_Unlock(&land.lock);
            if (!land.slot) {
                LandSlot *slots=calloc(LAND_SLOTS,sizeof *slots);
                if (!slots) {
                    LightLock_Lock(&land.lock);
                    land.count=land.busy=0;
                    land.disabled=1;
                    LightLock_Unlock(&land.lock);
                    return;
                }
                LightLock_Lock(&land.lock);
                land.slot=slots;
                LightLock_Unlock(&land.lock);
            }
            if (!fp) fp=fopen(land.path,"rb");
            if (fp) land_load(fp,key);
            LightLock_Lock(&land.lock);
            land.busy=0;
            LightLock_Unlock(&land.lock);
        }
        if (fp) fclose(fp);
    }
}

static void land_stop(void)
{
    if (!land.active) return;
    __atomic_store_n(&land.stop,1,__ATOMIC_RELEASE);
    LightEvent_Signal(&land.event);
}
