"""Verify the move picture uploads and scrolled sampling against a full 512x512 decode."""
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
feedback = (here / "feedback.inc").read_text()
backdrop = (here / "backdrop.inc").read_text()
code = r"""
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "pica.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef struct { void *data; int filter; } C3D_Tex;
typedef int C3D_TexEnv;
typedef int GPU_TEXTURE_FILTER_PARAM;
enum { GPU_RGBA5551, GPU_REPEAT, GPU_LINEAR=1, GPU_NEAREST=2 };
enum { GPU_ONE_MINUS_DST_ALPHA=4, GPU_DST_ALPHA, GPU_ONE };
static struct { int tex_offset; } rigid;
static struct { unsigned width; } field={320};
static u16 *shadow;
static unsigned calls,bytes,draws,fail,released;
static float offset[2],sampled[2];
static int blend[4],stage_env;
enum { CACHE_SIZE=8 };
static struct { unsigned epoch; } cache[CACHE_SIZE];
static unsigned epoch=20,discarded,room=1;
static int can_reuse=1;
#define ctr_bind_discard(c) ((c)->epoch=0,++discarded,room=1)
static int C3D_TexInit(C3D_Tex *t,unsigned w,unsigned h,int f)
{
    assert(w==512 && h==256 && f==GPU_RGBA5551);
    if (fail || !room) return 0;
    t->data=malloc(w*h*2);
    shadow=malloc(w*h*2);
    /* The GPU sees only what was flushed. */
    memset(t->data,0x5a,w*h*2);
    memset(shadow,0xa5,w*h*2);
    return 1;
}
static void C3D_TexDelete(C3D_Tex *t) { free(t->data); free(shadow); shadow=NULL; ++released; }
#define C3D_TexSetWrap(t,a,b) assert((a)==GPU_REPEAT && (b)==GPU_REPEAT)
#define C3D_TexSetFilter(t,a,b) ((t)->filter=(a))
#define C3D_GetTexEnv(i) (&stage_env)
#define C3D_TexEnvSrc(e,...) ((void)(e))
#define C3D_AlphaBlend(m,n,a,b,c,d) (blend[0]=(a),blend[1]=(b),blend[2]=(c),blend[3]=(d))
#define C3D_FVUnifSet(s,id,a,b,c,d) (assert((id)==rigid.tex_offset),offset[0]=(a),offset[1]=(b))
#define C3D_TexBind(i,t) assert((t)->data)
#define C3D_DrawArrays(mode,first,n) (assert((first)==6 && (n)==6),memcpy(sampled,offset,sizeof offset),++draws)
""" + feedback[feedback.index("static inline unsigned tile_offset"):feedback.index("/* The active image ends")] \
    + feedback[feedback.index("static inline u16 pica_5551"):feedback.index("/* The live pages may change")] + r"""
static void GSPGPU_FlushDataCache(const u16 *p,unsigned n);
""" + backdrop + r"""
static void GSPGPU_FlushDataCache(const u16 *p,unsigned n)
{
    const u16 *base=art.tex.data;
    assert(p>=base && p+n/2<=base+512*256);
    memcpy(shadow+(p-base),p,n);
    ++calls;
    bytes+=n;
}
static u8 map[8192],chars[2][16384],pal[512];
static PicaBackdrop in={{map,{chars[0],chars[1]},pal},0,0};
static unsigned checks;
static u16 reference(unsigned x,unsigned y)
{
    x&=511; y&=511;
    unsigned block=(y/256)*2+x/256, at=block*2048+((y/8&31)*32+(x/8&31))*2;
    unsigned e=map[at]|map[at+1]<<8, px=x&7, py=y&7;
    if (e&1024) px=7-px;
    if (e&2048) py=7-py;
    const u8 *page=in.tiles.chars[(e>>9)&1];
    unsigned v=page ? page[(e&511)*32+py*4+px/2] : 0;
    v=px&1 ? v>>4 : v&15;
    unsigned c=(e>>12)*16+v;
    return v ? pica_5551(pal[2*c]|pal[2*c+1]<<8) : 0;
}
static void check(void)
{
    calls=bytes=0;
    assert(art_upload(&in) && calls<=1);
    art_draw();
    assert(!offset[0] && !offset[1]);
    assert(blend[0]==GPU_ONE_MINUS_DST_ALPHA && blend[1]==GPU_DST_ALPHA &&
           blend[2]==GPU_ONE_MINUS_DST_ALPHA && blend[3]==GPU_ONE);
    /* Texel centres of the static 320x192 rectangle, one spare each way
     * for the filter. T runs from the bottom of the texture. */
    for (int y=-1;y<=192;++y) for (int x=-1;x<=320;++x) {
        float u=(.625f*((x+.5f)/320)-.0625f+sampled[0])*512, v=(1-.75f*((y+.5f)/192)+sampled[1])*256;
        int tx=(int)(u+1024)-1024, row=255-((int)(v+1024)-1024);
        unsigned k=((tx&511)&~7)*8+((row&255)&~7)*512;
        static const u8 spread[8]={0,1,4,5,16,17,20,21};
        k+=spread[tx&7]+2*spread[row&7];
        assert(shadow[k]==reference(in.hofs-32+x,in.vofs+y));
    }
    ++checks;
}
static unsigned seed=0x51a7;
static unsigned next(void) { seed=seed*1664525u+1013904223u; return seed>>8; }
int main(void)
{
    for (unsigned i=0;i<sizeof map;++i) map[i]=next();
    for (unsigned i=0;i<32768;++i) chars[i>>14][i&16383]=next();
    for (unsigned i=0;i<512;++i) pal[i]=next();
    fail=1;
    assert(!art_upload(&in) && !art.valid);
    fail=0;
    /* Only textures that no recent submission can still sample go. */
    for (unsigned i=0;i<CACHE_SIZE;++i) cache[i].epoch=i ? 20-i%4 : 0;
    room=discarded=0;
    can_reuse=1;
    assert(art_upload(&in) && art.valid && discarded==2 && !can_reuse);
    for (unsigned i=0;i<CACHE_SIZE;++i) assert(cache[i].epoch==(i && i%4<3 ? 20-i%4 : 0));
    art_release();
    released=0;
    rigid.tex_offset=-1;
    assert(!art_upload(&in));
    rigid.tex_offset=3;
    check(); assert(calls==1);
    check(); assert(!calls);
    for (unsigned i=0;i<700;++i) {
        switch (i%7) {
        case 0: in.vofs=(in.vofs+next()%24)&511; break;
        case 1: in.hofs=(in.hofs-next()%24)&511; break;
        case 2: for (unsigned j=0,b=next()&15;j<32;++j) pal[32*b+j]=next(); break;
        case 3: chars[next()&1][next()&16383]^=1+next()%255; break;
        case 4: map[next()&8191]^=1+next()%255; break;
        case 5: in.hofs=next()&511; in.vofs=next()&511; break;
        case 6: if (i%21==6) { field.width=field.width==400 ? 320 : 400; } break;
        }
        if (i==301) in.tiles.chars[1]=NULL;
        if (i==400) in.tiles.chars[1]=chars[1];
        check();
        assert(art.tex.filter==(field.width==400 ? GPU_LINEAR : GPU_NEAREST));
        if (i%7==6) assert(!bytes);
    }
    /* A one-row scroll must not convert the whole picture again. */
    art.filled=0; in.hofs=in.vofs=0; check(); assert(bytes==512*256*2);
    in.vofs=8; check(); assert(bytes==512*8*2);
    art_release();
    assert(released==1 && !art.valid);
    check(); assert(calls==1);
    art_release();
    printf("%u move pictures exact under scrolls, fades and rewrites, both filters.\n",checks);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "backdrop"
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-Wall", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", "-I", here, "-x", "c", "-", "-o", exe],
                   input=code, text=True, check=True)
    subprocess.run([exe], check=True)
