#!/usr/bin/env python3
"""Battle draws stay indexed. Field runs keep the exact listed corners and state."""
import subprocess, tempfile
from pathlib import Path

here = Path(__file__).parent
stage = (here / "battle_stage.inc").read_text()
code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef struct { float f[7]; u32 c; } PicaVertex;
typedef struct { unsigned tex,normal,key,attr; u16 first,count,wrap,cropped; } PicaBatch;
enum { PICA_POLYS=4096, PICA_VERTICES=PICA_POLYS*6, PICA_CORNERS=PICA_POLYS*4 };
static PicaVertex *vertices; static u16 *indices;
static struct { unsigned n,indices,packed; PicaBatch batch[PICA_POLYS]; } scene;
static struct { unsigned draws; struct { unsigned batch; } draw[64]; } skin;
static struct { unsigned draws,batch[64]; } rigid;
static struct { unsigned active; } battle_prefix;
static unsigned stride=32,lo,hi;
static unsigned pica_stride(void) { return stride; }
static void flush_range(void *p,unsigned a,unsigned b) { assert(p==vertices); lo=a; hi=b; }
''' + stage[stage.index("static inline int battle_same_surface"):stage.index("void pica_battle_end")] + r'''
#include "loose.inc"

/* The longest run a battle move produced, then field-only boundaries. */
static void check_runs(u8 *block,u8 *old,size_t bytes)
{
    for (unsigned i=0;i<65;++i)
        scene.batch[i]=(PicaBatch){.first=6*i,.count=6,.attr=0x000c00c0};
    for (unsigned i=0;i<65*6;++i) indices[i]=(i*7)%PICA_CORNERS;
    scene.n=64; scene.indices=64*6;
    u16 *saved=indices;
    for (unsigned mode=0;mode<5;++mode) {
        loose_prepare();
        assert(loose.n==1 && loose.batch[0]==0 && loose.last[0]==63 && loose.count[0]==384);
        memset(block+LOOSE_START,0xab,bytes-LOOSE_START);
        memcpy(old,block,bytes);
        switch (mode) {
        case 0: battle_prefix.active=1; break;
        case 1: loose.battle=1; break; /* Effect without a visible battler. */
        case 2: scene.packed=1; break;
        case 3: indices=NULL; break;
        case 4: scene.indices=0; break;
        }
        lo=hi=0;
        loose_prepare();
        assert(!loose.n && !lo && !hi && !memcmp(old,block,bytes));
        battle_prefix.active=loose.battle=scene.packed=0;
        indices=saved; scene.indices=64*6;
    }
    scene.n=65; scene.indices=65*6;
    loose_prepare();
    assert(loose.n==1 && loose.last[0]==63 && loose.count[0]==384);

    scene.n=2;
    const PicaBatch second=scene.batch[1];
    for (unsigned change=0;change<11;++change) {
        PicaBatch *b=scene.batch+1;
        *b=second;
        switch (change) {
        case 0: b->tex=1; break;
        case 1: b->normal=1; break;
        case 2: b->key=1; break;
        case 3: b->wrap=1; break;
        case 4: b->cropped=1; break;
        case 5: b->attr^=1u<<6; break;
        case 6: b->attr^=1u<<11; break;
        case 7: b->attr^=1u<<14; break;
        case 8: b->first+=3; break;
        case 9: b->count=5; break;
        case 10: b->attr^=0x01010000; break; /* Polygon ID and vertex alpha only. */
        }
        loose_prepare();
        assert(loose.n==(change==10 ? 1u : 2u));
    }
    scene.batch[1]=second;
    scene.n=9;
    rigid.draws=2; rigid.batch[0]=2; rigid.batch[1]=3;
    skin.draws=1; skin.draw[0].batch=5;
    scene.batch[7].count=0;
    scene.batch[8].first=scene.batch[7].first;
    loose_prepare();
    const unsigned starts[]={0,2,3,4,6,8};
    assert(loose.n==6);
    for (unsigned j=0;j<loose.n;++j) {
        assert(loose.batch[j]==starts[j] && loose.last[j]==starts[j]+(j==0));
        assert(loose.count[j]==(j ? 6 : 12));
    }
}

int main(void)
{
    const size_t main_bytes=LOOSE_START,all=LOOSE_START+LOOSE_CORNERS*sizeof(PicaVertex),pad=4096;
    u8 *block=aligned_alloc(4096,all+pad),*old=malloc(all+pad);
    assert(block && old);
    vertices=(PicaVertex *)block; indices=(u16 *)(vertices+PICA_CORNERS);
    memset(block,0,all+pad);
    check_runs(block,old,all+pad);
    unsigned copied=0,left=0,merged=0;
    srand(5);
    for (unsigned run=0;run<4000;++run) {
        stride=run&1 ? 28 : 32;
        for (size_t i=0;i<all+pad;i+=4) *(u32 *)(block+i)=(u32)rand()*2654435761u+i;
        scene.packed=run%97==0; scene.n=rand()%(run%5 ? 40 : 200);
        scene.indices=skin.draws=rigid.draws=0;
        int bone[200]={0},fixed[200]={0};
        for (unsigned i=0;i<scene.n;++i) {
            PicaBatch *b=scene.batch+i;
            b->first=scene.indices; b->count=3*(rand()%(rand()%4 ? 9 : 45));
            b->attr=(rand()%3 ? 31u : (unsigned)rand()%31)<<16 | 0xc0;
            b->tex=rand()%2;
            assert(scene.indices+b->count<=PICA_VERTICES);
            for (unsigned k=0;k<b->count;++k) indices[b->first+k]=rand()%PICA_CORNERS;
            scene.indices+=b->count;
            if (!(rand()%6) && skin.draws<64) { skin.draw[skin.draws++].batch=i; bone[i]=1; }
            else if (!(rand()%6) && rigid.draws<64) { rigid.batch[rigid.draws++]=i; fixed[i]=1; }
        }
        memcpy(old,block,all+pad); lo=hi=0;
        loose_prepare();
        assert(!memcmp(old,block,main_bytes) && !memcmp(old+all,block+all,pad));
        if (scene.packed) { assert(!loose.n); continue; }
        unsigned next=0,at=(LOOSE_START+stride-1)/stride,accepted=0;
        for (unsigned i=0;i<scene.n;++i) {
            const PicaBatch *b=scene.batch+i;
            const int inside=next && loose.last[next-1]>=i;
            const int see=((b->attr>>16)&31)<31 && b->count && b->count<=LOOSE_COUNT && !bone[i];
            if (!see || accepted==LOOSE_DRAWS || (at+b->count)*stride>all) {
                assert(!inside);
                left+=see;
                continue;
            }
            if (inside) {
                assert(!fixed[i-1] && !fixed[i] && battle_same_surface(b-1,b));
                ++merged;
            } else {
                assert(next<loose.n && loose.batch[next]==i && loose.slot[next]==at);
                assert(loose.last[next]>=i && loose.last[next]<scene.n);
                ++next;
            }
            for (unsigned k=0;k<b->count;++k)
                assert(!memcmp(block+(at+k)*stride,block+indices[b->first+k]*stride,stride));
            assert((at+b->count)*stride<=hi && at*stride>=lo);
            at+=b->count; ++accepted; ++copied;
            if (loose.last[next-1]==i) assert(loose.slot[next-1]+loose.count[next-1]==at);
        }
        assert(next==loose.n);
    }
    assert(copied>1000 && left && merged);
    printf("%u batches keep their exact corners, %u merged, %u left indexed for space\n",copied,merged,left);
    free(old); free(block);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "loose"
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    "-no-pie", "-I", here, "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
    subprocess.run([exe], check=True)
