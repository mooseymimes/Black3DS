/* gcc -std=c11 -O1 -Wall -Wextra -no-pie -fsanitize=address,undefined \
 *   ctr/present/tests/objects.c -o /tmp/black3ds-objects && /tmp/black3ds-objects
 * Simulate a GPU that sees only the byte ranges explicitly flushed. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../pica/pica.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef int C3D_BufInfo;
static C3D_BufInfo bound;
static unsigned ctr_native_res,vertexBytes,textureBytes;
static u16 atlas[256*256],pixels[256*256];
static PicaVertex vertices[128*6];
static u8 vram[5*16384],palette[512];
static struct {
    struct { struct { u16 *data; } tex; } sprites;
    u8 objects[256*192],palette[512];
} combat;

#define linearAlloc malloc
#define linearFree free
#define BufInfo_Init(b) (*(b)=0)
#define BufInfo_Add(b,v,s,n,f) (0)
#define C3D_GetBufInfo() (&bound)
#define C3D_SetBufInfo(b) (bound=*(b))
#define C3D_TexBind(i,t) ((void)0)
#define C3D_DrawArrays(m,f,n) assert((f)+(n)<=sprint.count*6)
static void GSPGPU_FlushDataCache(void *src,unsigned bytes);

/* Preserve the 8x8 tile footprint, with linear pixels inside a test tile.
 * Use distinct, nonzero tags for all visible 15-bit colors. */
static unsigned tile_offset(unsigned x,unsigned y)
{
    return (y&~7u)*256+(x&~7u)*8+(y&7)*8+(x&7);
}
static u16 pica_5551(unsigned v) { return (v&32767)+1; }
static void tile_decode(u16 *dst,const u8 *src,const u16 *row,unsigned flags)
{
    assert(!flags);
    for (unsigned i=0;i<64;++i) dst[i]=row[(src[i/2]>>(4*(i&1)))&15];
}

#include "../gx/objects.inc"

static void GSPGPU_FlushDataCache(void *src,unsigned bytes)
{
    uintptr_t at=(uintptr_t)src-(uintptr_t)sprint.vertices;
    if (at<sizeof vertices) {
        assert(bytes && !vertexBytes && bytes<=sizeof vertices-at);
        memcpy((u8 *)vertices+at,src,bytes);
        vertexBytes=bytes;
    } else {
        at=(uintptr_t)src-(uintptr_t)atlas;
        assert(bytes && !textureBytes && at<sizeof pixels && bytes<=sizeof pixels-at);
        memcpy((u8 *)pixels+at,src,bytes);
        textureBytes=bytes;
    }
}

static PicaObjBatch q;
static void check(void)
{
    vertexBytes=textureBytes=0;
    sprint_upload(&q,palette);
    unsigned n=0;
    for (int p=1;p>=0;--p) {
        sprint_draw(p);
        for (unsigned i=q.n;i>0;--i) {
            const PicaObj *o=&q.item[i-1];
            if (((o->c>>10)&1)!=p) continue;
            PicaVertex expected[6];
            sprint_quad(expected,o);
            assert(!memcmp(vertices+n,expected,sizeof expected));
            n+=6;
            unsigned deep=!!(o->a&0x2000),base=(o->c&1023)*64;
            for (unsigned y=0;y<o->h;++y) for (unsigned x=0;x<o->w;++x) {
                unsigned k=(y&~7u)*o->w+(x&~7u)*8+(y&7)*8+(x&7);
                unsigned off=base+(deep ? k : k/2);
                const u8 *page=q.pages[off>>14];
                unsigned col=page ? page[off&16383] : 0;
                if (!deep) {
                    col=(col>>(4*(k&1)))&15;
                    if (col) col+=16*(o->c>>12);
                }
                u16 want=col ? pica_5551(palette[2*col]|palette[2*col+1]<<8) : 0;
                assert(pixels[tile_offset(o->tx+x,o->ty+y)]==want);
            }
        }
        if (p) assert(sprint.split==n);
    }
    assert(n==6*q.n);
}

int main(void)
{
    assert(pica_sprint_ready());
    combat.sprites.tex.data=atlas;
    for (unsigned i=0;i<5;++i) q.pages[i]=vram+i*16384;
    for (unsigned i=0;i<256;++i) palette[i*2]=i;
    memset(vram,0x11,sizeof vram);
    memset(vram+255*64,16,256);
    q.n=3;
    q.item[0]=(PicaObj){0,0,0x3000,8,8,0,0};
    q.item[1]=(PicaObj){0x2008,8,0x4ff,16,16,8,0};
    q.item[2]=(PicaObj){8,16,0x1001,8,8,24,0};
    check();
    check();
    assert(!textureBytes && !vertexBytes);
    palette[2*113]^=1; /* unused bank */
    palette[0]^=1; /* transparent in both modes */
    palette[2*48]^=1; /* transparent in 4-bit bank 3 */
    check();
    assert(!textureBytes && !vertexBytes);
    palette[2*49]^=1;
    check();
    assert(textureBytes==128 && !vertexBytes);
    palette[2*16]^=1; /* visible only on the 8-bit object */
    check();
    assert(textureBytes==(8*256+16*8)*2 && !vertexBytes);
    q.item[2].c=0x5002; /* swap tile and bank without changing its quad */
    check();
    assert(textureBytes==128 && !vertexBytes);
    q.item[2].b=0x31ff; /* wrap and flip one object */
    check();
    assert(!textureBytes && vertexBytes==6*sizeof(PicaVertex));
    q.item[0].c|=0x400; /* change the plane and displace an unchanged quad */
    check();
    assert(!textureBytes && vertexBytes==12*sizeof(PicaVertex));
    q.pages[1]=NULL;
    check();
    q.pages[1]=vram+16384;
    vram[16384]=127;
    check();
    palette[2*127]^=1;
    check();
    assert(textureBytes && !vertexBytes);
    q.item[1].a^=0x2000; /* shifts the raw byte offset of the next sprite */
    check();
    assert(!vertexBytes);
    q.n=2;
    check();
    assert(!textureBytes && !vertexBytes);
    q.n=3;
    check();
    assert(textureBytes==128 && vertexBytes==6*sizeof(PicaVertex));
    /* Software composition reuses the raw bytes, palette and texture. */
    sprint.valid=0;
    memset(atlas,0,sizeof atlas);
    memset(pixels,0,sizeof pixels);
    palette[2*49]^=1;
    memcpy(combat.palette,palette,sizeof palette);
    check();
    puts("Battle OBJ palette banks, priority order, tile and vertex flushes passed.");
}
