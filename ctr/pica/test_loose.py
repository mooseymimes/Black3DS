#!/usr/bin/env python3
"""Ordered corners must be the listed ones, and stay in their own space."""
import subprocess, tempfile
from pathlib import Path

here = Path(__file__).parent
code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef struct { float f[7]; u32 c; } PicaVertex;
typedef struct { unsigned attr,first,count; } PicaBatch;
enum { PICA_POLYS=4096, PICA_VERTICES=PICA_POLYS*6, PICA_CORNERS=PICA_POLYS*4 };
static PicaVertex *vertices; static u16 *indices;
static struct { unsigned n,indices,packed; PicaBatch batch[PICA_POLYS]; } scene;
static struct { unsigned draws; struct { unsigned batch; } draw[64]; } skin;
static unsigned stride=32,lo,hi;
static unsigned pica_stride(void) { return stride; }
static void flush_range(void *p,unsigned a,unsigned b) { assert(p==vertices); lo=a; hi=b; }
#include "loose.inc"
int main(void)
{
    const size_t main_bytes=LOOSE_START,all=LOOSE_START+LOOSE_CORNERS*sizeof(PicaVertex),pad=4096;
    u8 *block=aligned_alloc(4096,all+pad),*old=malloc(all+pad);
    unsigned copied=0,left=0,full=0;
    srand(5);
    for (unsigned run=0;run<4000;++run) {
        stride=run&1 ? 28 : 32;
        vertices=(PicaVertex *)block; indices=(u16 *)(vertices+PICA_CORNERS);
        for (size_t i=0;i<all+pad;i+=4) *(u32 *)(block+i)=(u32)rand()*2654435761u+i;
        scene.packed=run%97==0; scene.n=rand()%(run%5 ? 40 : 200); scene.indices=0; skin.draws=0;
        for (unsigned i=0;i<scene.n;++i) {
            PicaBatch *b=scene.batch+i;
            b->first=scene.indices; b->count=3*(rand()%(rand()%4 ? 9 : 45));
            b->attr=(rand()%3 ? 31u : (unsigned)rand()%31)<<16 | 0xc0;
            for (unsigned k=0;k<b->count;++k) indices[b->first+k]=rand()%PICA_CORNERS;
            scene.indices+=b->count;
            if (!(rand()%6) && skin.draws<64) skin.draw[skin.draws++].batch=i;
        }
        memcpy(old,block,all+pad); lo=hi=0;
        loose_prepare();
        assert(!memcmp(old,block,main_bytes) && !memcmp(old+all,block+all,pad));
        if (scene.packed) { assert(!loose.n); continue; }
        unsigned next=0,at=(LOOSE_START+stride-1)/stride;
        for (unsigned i=0;i<scene.n;++i) {
            const PicaBatch *b=scene.batch+i; int bone=0;
            for (unsigned k=0;k<skin.draws;++k) bone|=skin.draw[k].batch==i;
            const int see=((b->attr>>16)&31)<31 && b->count && b->count<=LOOSE_COUNT && !bone;
            if (next<loose.n && loose.batch[next]==i) {
                assert(see && loose.slot[next]==at);
                for (unsigned k=0;k<b->count;++k)
                    assert(!memcmp(block+(at+k)*stride,block+indices[b->first+k]*stride,stride));
                assert((at+b->count)*stride<=all && (at+b->count)*stride<=hi && at*stride>=lo);
                at+=b->count; ++next; ++copied;
            } else if (see) {
                assert(next==LOOSE_DRAWS || (at+b->count)*stride>all); ++left; full=1;
            }
        }
        assert(next==loose.n);
    }
    assert(copied>1000 && full);
    printf("%u see-through draws keep their exact corners, %u wait for room in a full area\n",copied,left);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "loose"
    subprocess.run(["gcc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                    "-I", here, "-x", "c", "-", "-o", exe], input=code, text=True, check=True)
    subprocess.run([exe], check=True)
