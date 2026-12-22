"""Verify the actual battle texture uploads against full visible-frame conversion."""
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
feedback = (here / "feedback.inc").read_text()
field = (here / "field.inc").read_text()
code = r"""
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "pica.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef struct { void *data; } C3D_Tex;
typedef int C3D_RenderTarget;
""" + feedback[:feedback.index("static struct {")] + r"""
static struct { TileCache bg[2]; PicaVertex quad[6]; } fx;
static struct { int valid; unsigned planes; } sprint;
""" + field[field.index("static struct {\n    TileCache extra;"):field.index('#include "../present/gx/objects.inc"')] + r"""
static u16 front[2][256*256], rear[2][256*256];
static u8 pixels[256*192],pal[512],mask[256*192/8];
static unsigned calls,bytes,count;
static int fail;
static int make_surface(PicaSurface *s,int render,int depth)
{
    assert(!render && !depth);
    s->tex.data=s==&combat.sprites ? front[0] : rear[0];
    return s->valid=!fail;
}
static void GSPGPU_FlushDataCache(u16 *p,unsigned n)
{
    u16 (*surface)[256*256]=(uintptr_t)p-(uintptr_t)front[0]<sizeof front[0] ? front : rear;
    assert(p>=surface[0] && p+n/2<=surface[0]+256*200);
    memcpy(surface[1]+(p-surface[0]),p,n);
    calls++;
    bytes+=n;
}
/* test_backdrop.py covers the move pictures themselves. */
static struct { int valid; unsigned idle; } art;
static unsigned pictures,dropped;
static int art_upload(const PicaBackdrop *in) { assert(in); ++pictures; return art.valid=!fail; }
static void art_release(void) { art.valid=0; ++dropped; }
static void sprint_upload(const PicaObjBatch *q,const u8 *colors)
{
    assert(q && colors);
    sprint.valid=1;
    memset(front,0xcd,sizeof front);
    memset(combat.objects,0x48,sizeof combat.objects);
    memcpy(combat.palette,colors,512);
}
""" + feedback[feedback.index("static inline unsigned tile_offset"):feedback.index("static C3D_Tex *feedback_source")] + field[field.index("static int battle_upload("):field.index("/* A 4:5 stretch")] + r"""
static PicaBattle b={.obj=pixels,.palette=pal};
typedef int C3D_BufInfo;
static int buffers,blocked;
static unsigned prepared,finished,begun,draws,ends,flushed;
static struct { unsigned width,height,clear,alpha; } scene={320,192};
static struct { unsigned width,height; PicaSurface image; } field;
static unsigned ctr_native_res,ctr_collect,ctr_native_frames,ctr_gpu_fades;
static int field_init(void) { return 1; }
static void battle_prepare_draw(void) { ++prepared; }
static void pica_prepare_textures(void) { ++finished; }
static int C3D_FrameBegin(int flag) { ++begun; return !blocked; }
#define field_clear(...) ((void)0)
#define C3D_FrameDrawOn(...) ((void)0)
#define C3D_AlphaTest(...) ((void)0)
#define flush_geometry(...) (++flushed)
#define draw_view(...) (++draws)
#define C3D_GetBufInfo() (&buffers)
#define BufInfo_Init(...) ((void)0)
#define BufInfo_Add(...) ((void)0)
#define field_layers(...) ((void)0)
#define master_fade(...) ((void)0)
#define C3D_SetBufInfo(...) ((void)0)
#define C3D_AlphaBlend(...) ((void)0)
#define field_end(...) (++ends)
""" + field[field.index("int pica_direct("):field.index("static void field_copy(")] + r"""
static void direct(void)
{
    /* An opaque fade must not even allocate a sprite surface. On
     * re-entry upload the current image, including changes made while
     * the display was hidden. Test both eyes under one frame fence. */
    fail=1;
    assert(pica_direct(0,1,0,NULL,NULL,16,0,&b,0x4010)==1);
    assert(!combat.sprites.valid && !prepared && !finished && !flushed && ends==1);
    fail=0;
    scene.height=384;
    pixels[4]=13;
    blocked=1;
    assert(!pica_direct(0,2,0,NULL,NULL,16,0,&b,0));
    assert(prepared==1 && finished==1 && !flushed && !draws && ends==1);
    blocked=0;
    pixels[4]=17;
    assert(pica_direct(0,2,0,NULL,NULL,16,0,&b,0x800f)==2);
    assert(prepared==2 && finished==2 && flushed==1 && draws==2 && ends==2 && begun==3);
    assert(front[1][tile_offset(4,0)]==pica_5551(pal[34]|pal[35]<<8));
    /* A picture that cannot upload rejects the frame before the fence.
     * Its texture outlives the effect by 600 displays. */
    PicaBackdrop picture={0};
    b.art=&picture;
    fail=1;
    assert(!pica_direct(0,2,0,NULL,NULL,16,0,&b,0) && begun==3);
    fail=0;
    assert(pica_direct(0,2,0,NULL,NULL,16,0,&b,0)==2 && pictures==2 && art.valid);
    b.art=NULL;
    for (unsigned i=0;i<600;++i) assert(pica_direct(0,2,0,NULL,NULL,16,0,NULL,0)==2 && art.valid);
    assert(pica_direct(0,2,0,NULL,NULL,16,0,NULL,0)==2 && !art.valid && dropped==1);
    puts("Opaque fade, blocked frame and stereo resume checked with changed HUD.");
}
static void check(void)
{
    calls=bytes=0;
    assert(battle_upload(&b) && !sprint.valid && combat.valid);
    assert(calls<=1+!!b.behind);
    ++count;
    for (unsigned y=0;y<=192;y++) for (unsigned x=0;x<256;x++) {
        unsigned i=(y==192 ? 191 : y)*256+x,k=tile_offset(x,y);
        unsigned color=pixels[i]*2;
        u16 v=color ? pica_5551(pal[color]|pal[color+1]<<8) : 0;
        int back=b.behind && (mask[i>>3]&(1u<<(i&7)));
        assert(front[1][k]==(back ? 0 : v));
        if (b.behind) assert(rear[1][k]==(back ? v : 0));
    }
}
static unsigned seed=0x9199;
static unsigned next(void) { return seed=seed*1664525u+1013904223u; }
int main(void)
{
    for (unsigned i=0;i<sizeof pal;i++) pal[i]=next()>>24;
    direct();
    combat.sprites.valid=0;
    combat.valid=0;
    fail=1;
    assert(!battle_upload(&b));
    fail=0;
    check(); assert(bytes==102400);
    check(); assert(!calls);
    pixels[1616]=7;
    check(); assert(bytes==4096);
    pixels[49151]=18;
    check(); assert(bytes==8192);
    b.behind=mask;
    fail=1;
    assert(!battle_upload(&b));
    fail=0;
    check(); assert(bytes==204800);
    mask[202]=1;
    check(); assert(bytes==8192);
    mask[6143]=128;
    check(); assert(bytes==16384);
    PicaObjBatch quads={0};
    for (unsigned t=0;t<512;t++) {
        switch (t%8) {
        case 0: case 1: pixels[next()%sizeof pixels]^=t+1; break;
        case 2: mask[next()%sizeof mask]^=t+1; break;
        case 3: pal[next()%sizeof pal]^=t+1; break;
        case 4: b.behind=b.behind ? NULL : mask; break;
        case 5: b.quads=&quads;assert(battle_upload(&b) && !combat.valid);
                b.quads=NULL;break;
        case 6: for (unsigned j=0;j<110;j++) pixels[next()%sizeof pixels]=j+1;
        }
        check();
        if (t%8==7) assert(!bytes);
    }
    printf("%u exact battle OBJ uploads. One band flushes 4096 bytes per plane, unchanged frames flush zero.\n",count);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "battle_upload"
    subprocess.run(["gcc", "-std=c11", "-O2", "-no-pie", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", "-I", here, "-x", "c", "-", "-o", exe],
                   input=code, text=True, check=True)
    subprocess.run([exe], check=True)
