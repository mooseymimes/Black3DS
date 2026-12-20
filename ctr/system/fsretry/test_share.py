"""Exercise independent NitroFS windows over one borrowed, immutable stream."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
base = Path(os.environ.get('EIDOS_SOURCE', here.parents[2] / '.tools/eidos')).resolve() / 'sdk'
driver = r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int streams,opens,locked,beside,fail_seek,short_read,fail_alloc;
static int fail_open,wrong_size,reads,fail_land;
static FILE *start(const char *path,const char *mode)
{
    if (fail_open) { fail_open=0; errno=EMFILE; return NULL; }
    FILE *fp=fopen(path,mode);
    assert(fp && !strcmp(mode,"rb"));
    ++opens;
    ++streams;
    return fp;
}
static int finish(FILE *fp) { assert(streams>0); --streams; return fclose(fp); }
static int seek_file(FILE *fp,long pos,int dir)
{
    if (fail_seek) { fail_seek=0; errno=EIO; return -1; }
    return fseek(fp,pos,dir);
}
static long tell_file(FILE *fp) { return ftell(fp)+wrong_size; }
static size_t read_file(void *out,size_t len,size_t n,FILE *fp)
{
    ++reads;
    if (short_read) { short_read=0; n/=2; }
    return fread(out,len,n,fp);
}
static void *allocate(size_t n,size_t len) { return fail_alloc ? NULL : calloc(n,len); }
static void *try_alloc(size_t n)
{
    if (fail_land && n==248*1024) { errno=ENOMEM; return NULL; }
    return malloc(n);
}
#define malloc try_alloc
#define fopen start
#define fclose finish
#define fread read_file
#define fseek seek_file
#define ftell tell_file
#define calloc allocate
#include "fs.c"
#undef fopen
#undef fclose
#undef fread
#undef fseek
#undef ftell
#undef calloc
#undef malloc

enum { LENGTH=131072 };
static const char path[]="data/a/9/9/9",rel[]="a/9/9/9";
int ctr_bench_reference;
static const char *root="data";
const char *bw_data_root(void) { return root; }
int bw_thread_beside(void) { return beside; }
int bw_overlay_is_loaded(u32 id) { return 0; }
void bw_shared_lock(void) { ++locked; }
void bw_shared_unlock(void) { assert(locked>0); --locked; }
void bw_panic(const char *what,u32 address,const char *detail) { abort(); }
void ctr_event(const char *stage,unsigned id,unsigned value) { abort(); }

/* Mimic a mod changing two whole archives while a partial window stays
 * open. The SDK probes and snapshots a file outside FS_ReadFile. */
static u8 *adopted;
static unsigned refs;
u32 bw_narc_count(const u8 *p,u32 n) { abort(); }
int bw_data_path(char *out,size_t n,const char *name) { abort(); }
int bw_vfs_build_merged(const char *name,u8 **out,u32 *n)
{
    *n=LENGTH;
    *out=memset(malloc(LENGTH),0x13,LENGTH);
    return 1;
}
int bw_narc_restamp(const u8 *old,u32 n,const u8 *fresh,u32 m,u8 **out,u32 *size)
{
    assert(n==LENGTH && m==n);
    if (!memcmp(old,fresh,n)) return 0;
    *size=m;
    *out=memcpy(malloc(m),fresh,m);
    return 1;
}
u32 bw_vfs_adopt(const char *name,u8 *image,u32 length,u32 users)
{
    assert(!refs && users==2);
    adopted=image;
    refs=users;
    return 1;
}
void bw_vfs_release(u32 handle)
{
    assert(handle==1 && refs);
    if (!--refs) { free(adopted); adopted=NULL; }
}

static u8 byte_at(u32 pos) { return (u8)(pos*37u+(pos>>7)*13u+(pos>>15)); }
static void read_at(BwFsRecord *r,u32 pos,u32 len,u32 expected)
{
    u8 data[8193];
    assert(len<=8192 && FS_SeekFile(r,(s32)pos,0));
    data[expected]=0x91;
    assert(FS_ReadFile(r,data,len)==(s32)expected && data[expected]==0x91);
    for (u32 i=0;i<expected;++i)
        assert(data[i]==(slot_at(r->slot-1)->fp ? byte_at(pos+r->base+i) : 0x13));
    assert(FS_GetFilePosition(r)==pos+expected);
}
static void reset(void)
{
    ctr_drop_idle_files();
    assert(!locked && !streams && !ctr_shared_borrows && !refs);
    opens=0;
}
static void pair(const char *name,int share)
{
    BwFsRecord a,b;
    assert(!bw_fs_open(&a,name) && !bw_fs_open(&b,name));
    assert(streams==2-share && ctr_haven_shared_count()==(unsigned)share);
    assert(FS_CloseFile(&a) && FS_CloseFile(&b));
    reset();
}

/* Read past the page cache without issuing a game seek. The resumed stream
 * was just measured at EOF, so trusting a stale at_ok would short-read. */
static void resume_read(BwFsRecord *r,u32 pos)
{
    u8 data[6000];
    assert(FS_GetFilePosition(r)==pos);
    assert(FS_ReadFile(r,data,sizeof data)==sizeof data);
    for (u32 i=0;i<sizeof data;++i) assert(data[i]==byte_at(r->base+pos+i));
    assert(FS_GetFilePosition(r)==pos+sizeof data);
}

static void home(int share)
{
    BwFsRecord a,b,c,idle,mod,mem;
    u8 image[100],out[24];
    memset(image,0x42,sizeof image);
    assert(!open_window(&a,path,0,BW_FS_NO_ID,999,rel));
    assert(!open_window(&b,path,9000,80000,999,NULL));
    assert(!bw_fs_open(&c,"data/a/9/9/x"));
    assert(!bw_fs_open(&mod,"mods/a/9/9/9"));
    assert(!bw_fs_open_memory(&mem,image,sizeof image));
    assert(!bw_fs_open(&idle,"data/extra/a/9/9/9") && FS_CloseFile(&idle));
    read_at(&a,500,6000,6000);
    read_at(&b,20000,6000,6000);
    read_at(&c,33444,6000,6000);
    read_at(&mod,4000,6000,6000);
    assert(FS_SeekFile(&mem,11,0));
    BwFsSlot *sa=slot_at(a.slot-1),*sb=slot_at(b.slot-1),*sc=slot_at(c.slot-1);
    FILE *untouched=slot_at(mod.slot-1)->fp;
    unsigned count=3-share,closed=99,other=99;
    assert(sc->at_ok && untouched && streams==count+2);
    assert(ctr_home_park(&closed,&other)==count && closed==1 && other==1);
    assert(!sa->fp && !sb->fp && !sc->fp && !sc->at_ok);
    assert(streams==1 && !locked && slot_at(mod.slot-1)->fp==untouched);
    assert(slot_at(mem.slot-1)->mem==image && ctr_shared_borrows==(unsigned)share);
    closed=other=99;
    assert(!ctr_home_park(&closed,&other) && !closed && other==1 && streams==1);

    /* One failed measurement leaves exactly one physical file parked.
     * Every owner of the same stream must remain in the same state. */
    fail_seek=1;
    assert(ctr_home_reopen()==1 && !fail_seek && streams==count);
    assert((!sa->fp)+(!share && !sb->fp)+(!sc->fp)==1);
    assert(!share || sa->fp==sb->fp);
    int attempts=opens;
    assert(!ctr_home_reopen() && !ctr_home_reopen());
    assert(opens==attempts+1 && streams==count+1 && !locked);
    assert(sa->fp && sb->fp && sc->fp && (sa->fp==sb->fp)==share);
    assert(!sa->at_ok && !sb->at_ok && !sc->at_ok);
    assert(slot_at(mod.slot-1)->fp==untouched && slot_at(mem.slot-1)->mem==image);
    resume_read(&c,39444);
    resume_read(&b,26000);
    resume_read(&a,6500);
    resume_read(&mod,10000);
    assert(FS_GetFilePosition(&mem)==11 && FS_ReadFile(&mem,out,sizeof out)==sizeof out);
    assert(!memcmp(out,image+11,sizeof out));
    assert(FS_CloseFile(&mem) && FS_CloseFile(&mod) && FS_CloseFile(&c) && FS_CloseFile(&a));
    assert(!ctr_shared_borrows);

    /* Leave the partial window as the last owner. Reopening requires the
     * exact original host file size, not merely enough bytes for its window. */
    assert(ctr_home_park(&closed,&other)==1 && closed==count-1 && !other && !streams);
    fail_open=1;
    assert(ctr_home_reopen()==1 && !fail_open && !streams && !sb->fp);
    for (wrong_size=-1;wrong_size<=1;wrong_size+=2) {
        assert(ctr_home_reopen()==1 && !streams && !sb->fp && !locked);
    }
    wrong_size=0;
    assert(!ctr_home_reopen() && streams==1 && sb->fp && !sb->at_ok);
    resume_read(&b,32000);
    assert(FS_CloseFile(&b));

    /* A prefetcher borrowing the stream between uses has no game slot.
     * Parking it would lose the caller's only live FILE pointer. */
    u32 end=0;
    FILE *borrowed=open_take(path,&end);
    assert(borrowed && end==LENGTH);
    attempts=opens;
    assert(!ctr_home_park(&closed,&other) && !closed && !other && streams==1);
    assert(!ctr_home_reopen() && opens==attempts);
    assert(!fseek(borrowed,8192,SEEK_SET) && fgetc(borrowed)==byte_at(8192));
    open_give(borrowed);
    reset();
}

static void large(const char *name,u32 pos,u32 n,int hit,int mask)
{
    BwFsRecord r;
    static u8 out[150001];
    assert(n<sizeof out && !bw_fs_open(&r,name) && FS_SeekFile(&r,pos,0));
    int prev=reads;
    u32 expected=short_read ? n/2 : n;
    out[expected]=0x91;
    assert(FS_ReadFile(&r,out,n)==(s32)expected && out[expected]==0x91);
    assert(FS_GetFilePosition(&r)==pos+expected && reads-prev==1-hit);
    for (u32 i=0;i<expected;++i) assert(out[i]==(byte_at(pos+i)^mask));
    assert(FS_CloseFile(&r));
}

static void field_return(int enabled)
{
    const char *map="data/a/2/2/9";
    BwFsRecord r;
    ctr_prefetch_overlay(21);
    assert(!bw_fs_open(&r,path));
    read_at(&r,100,1600,1600);
    read_at(&r,7000,6000,6000);
    large("data/a/0/1/4",152692,38348,0,0);
    large("data/a/1/7/6",468,63276,0,0);
    short_read=1;
    large(map,468,149304,0,0);
    large(map,468,149304,0,0);
    ctr_field_leave();
    ctr_prefetch_overlay(91);
    /* Each stream of menu requests exceeds the respective FIFO budget. */
    for (u32 i=0;i<60;++i) {
        read_at(&r,20000+500*i,1800,1800);
        read_at(&r,30000+500*i,6200,6200);
    }
    ctr_prefetch_overlay(131);
    large(map,900,149304,0,0);
    ctr_prefetch_overlay(21);
    int prev=reads;
    read_at(&r,100,1600,1600);
    read_at(&r,7000,6000,6000);
    if (CTR_BROOK_ACTIVE && CTR_STRIDE_ACTIVE) assert(reads==prev);
    assert(FS_CloseFile(&r));
    for (int battle=0;battle<2;++battle) {
        if (battle) {
            ctr_prefetch_overlay(93);
            large(map,468,149304,0,0);
            ctr_prefetch_overlay(21);
        }
        large("data/a/0/1/4",152692,38348,enabled,0);
        large("data/a/1/7/6",468,63276,enabled,0);
        large(map,468,149304,enabled,0);
    }
    large("mods/a/2/2/9",468,149304,0,255);
    large("data/extra/a/2/2/9",468,149304,0,255);
    large(map,468,149304,enabled,0);
    root="copy";
    large("copy/a/2/2/9",468,149304,0,255);
    large("copy/a/2/2/9",468,149304,enabled,255);
    root="data";
    large(map,468,149304,0,0);
    large(map,470,149304,0,0);
    large(map,470,149306,0,0);
    large(map,470,149505,0,0);
    large(map,470,149306,enabled,0);
    reset();
}

int main(int argc,char **argv)
{
    int active=atoi(argv[1]);
    ctr_bench_reference=atoi(argv[2]);
    assert(ctr_share_path(path)==active);
    for (const char **p=(const char *[]){"data/a/9/9/x","data/extra/a/9/9/9",
             "data/wb_sound_data.sdat","mods/a/9/9/9","data/a/9/9/99",NULL};*p;++p)
        pair(*p,0);
    beside=1;
    pair(path,0);
    beside=0;
    pair(path,active);
    BwFsRecord a,b,c,bad;
    assert(!open_window(&a,path,0,BW_FS_NO_ID,999,rel));
    read_at(&a,0,6000,6000);
    assert(!open_window(&b,path,9000,80000,999,NULL));
    assert(opens==2-active);
    read_at(&b,1500,6500,6500);
    read_at(&a,6000,6000,6000);
    read_at(&b,8000,110,110);
    read_at(&a,12000,8,8);
    read_at(&b,8000,110,110);
    read_at(&b,79983,300,17);
    if (active) {
        fail_seek=1;
        assert(FS_ReadFile(&a,(u8[5000]){0},5000)==-1 && !fail_seek);
        assert(FS_GetFilePosition(&a)==12008);
    }
    short_read=1;
    read_at(&b,18000,6400,3200);
    read_at(&a,12008,5300,5300);
    read_at(&b,21200,5500,5500);
    short_read=1;
    read_at(&a,62000,16,16); /* Retry the exact read after a failed page fill. */
    assert(!short_read);
    assert(!open_window(&c,path,0,BW_FS_NO_ID,999,rel));
    u32 n=0;
    assert(!open_take(path,&n)); /* The prefetcher cannot borrow a busy file. */
    assert(bw_fs_archive_open(rel,&n)==2 && n==byte_at(24)+256u*byte_at(25));
    read_at(&b,26700,5600,5600);
    assert(open_window(&bad,path,LENGTH,1,999,NULL)==-1);
    assert(!FS_CloseFile(&bad) && ctr_haven_shared_count()==2u*active);
    assert(!ctr_haven_shared_count());
    ctr_drop_idle_files();
    assert(streams==3-2*active);
    assert(bw_fs_archive_swap(rel)==2 && refs==2);
    read_at(&a,100,120,120);
    read_at(&c,4100,1000,1000);
    read_at(&b,32300,6000,6000);
    assert(FS_CloseFile(&a) && FS_CloseFile(&b) && FS_CloseFile(&c));
    reset();

    /* Overflow the first SDK slot block, roll back a failed claim,
     * then leave the first reader as the sole borrower. */
    BwFsRecord files[SLOT_BLOCK];
    for (unsigned i=0;i<SLOT_BLOCK;++i) assert(!bw_fs_open(&files[i],path));
    assert(opens==(active ? 1 : SLOT_BLOCK));
    fail_alloc=1;
    assert(bw_fs_open(&bad,path)==-1);
    fail_alloc=0;
    assert(ctr_haven_shared_count()==(active ? SLOT_BLOCK-1 : 0));
    read_at(&files[0],0,6400,6400);
    for (unsigned i=SLOT_BLOCK-1;i;--i) {
        read_at(&files[i],i*800,5400,5400);
        assert(FS_CloseFile(&files[i]));
    }
    ctr_drop_idle_files();
    assert(streams==1 && !ctr_shared_borrows);
    read_at(&files[0],6400,6000,6000);
    assert(FS_CloseFile(&files[0]));
    reset();
    home(active);
    fail_land=argc>4;
    field_return(CTR_BROOK_ACTIVE && !fail_land);
    printf("%s: field return, short reads, path isolation and %s passed\n",
           argv[3],fail_land ? "allocation fallback" : "range boundaries");
    printf("%s: HOME parks, retries, exact sizes and independent resume passed\n",argv[3]);
    printf("%s: independent windows, page fallback, retries, mod swap, 64 readers on %d stream(s)\n",
           argv[3],active ? 1 : SLOT_BLOCK);
}
"""

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    sdk = work / 'sdk'
    sdk.mkdir()
    for name in ('fs.c', 'mi_dma.c', 'dsmem.c', 'vfs.c', 'mem_fast.c'):
        shutil.copyfile(base / name, sdk / name)
    for script in (here.parent/'perf.py', here/'patch.py', here/'sound.py', here/'share.py'):
        subprocess.run([sys.executable, '-B', script, work], check=True)
    once = (sdk/'fs.c').read_bytes()
    subprocess.run([sys.executable, '-B', here/'share.py', work], check=True)
    assert (sdk/'fs.c').read_bytes() == once
    data = bytes((i*37 + (i>>7)*13 + (i>>15)) & 255 for i in range(131072))
    for name in ('data/a/9/9/9', 'data/a/9/9/x', 'data/extra/a/9/9/9',
                 'data/wb_sound_data.sdat', 'mods/a/9/9/9', 'data/a/9/9/99'):
        path = work/name
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(data)
    land = bytes((i*37 + (i>>7)*13 + (i>>15)) & 255 for i in range(200000))
    for name in ('data/a/0/1/4', 'data/a/1/7/6', 'data/a/2/2/9',
                 'mods/a/2/2/9', 'data/extra/a/2/2/9', 'copy/a/2/2/9'):
        path = work/name
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(land if name.startswith('data/a/') else bytes(x ^ 255 for x in land))
    env = os.environ.copy()
    env.pop('EIDOS_NO_FILE_CACHE', None)
    extra = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie'] if os.getenv('SANITIZE') else []
    for flags, cases in ((['-D__3DS__', '-DCTR_BENCHMARK'], [(1,0,'Haven'), (0,1,'Brook')]),
                         ([], [(0,0,'host')])):
        subprocess.run([os.getenv('CC','gcc'), '-std=gnu11', '-O2', '-ffunction-sections',
                        '-fdata-sections', '-Wl,--gc-sections', *extra, *flags, '-I', sdk,
                        '-I', base, '-I', here.parents[1], '-x', 'c', '-', '-o', work/'driver'],
                       input=driver, text=True, check=True)
        for active, reference, label in cases:
            subprocess.run([work/'driver', str(active), str(reference), label],
                           cwd=work, env=env, check=True)
            if active:
                subprocess.run([work/'driver', str(active), str(reference), label, 'fail'],
                               cwd=work, env=env, check=True)
