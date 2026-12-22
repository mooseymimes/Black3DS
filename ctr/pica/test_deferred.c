/* Resolve after trashing GX RAM. Compare indexed draws rather than unused
 * vertex slots, since each deferred run reserves its worst-case size. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "g3d.h"
#include "pica/pica.h"
#define CTR_LATE
int ctr_collect=1;
unsigned ctr_late_queued,ctr_late_dropped,ctr_late_done;
unsigned ctr_defer_queued,ctr_defer_done,ctr_defer_dropped;
#include "pica/mesh_stage.inc"
#include "pica/deferred.inc"

static G3dVertex verts[CTR_DEFER_VERTS];
static G3dPoly polys[PICA_POLYS];
static u32 idx[PICA_CORNERS];
static PicaVertex out[2][PICA_CORNERS];
static u16 elements[2][PICA_VERTICES],remap[PICA_CORNERS];
static unsigned seed=7;
static u32 random_word(void) { return seed=seed*1664525u+1013904223u; }

int main(void)
{
    G3dTarget t={.width=320,.height=192,.depth=malloc(320*192*4),.under=malloc(320*192*4)};
    G3dGeom g={.verts=verts,.polys=polys,.idx=idx,.n_polys=PICA_POLYS,
               .n_verts=CTR_DEFER_VERTS,.n_idx=PICA_CORNERS};
    assert(t.depth && t.under);
    ctr_defer_begin(&t,&g,out[0],0);
    assert(!ctr_defer.work);
    ++g.n_verts;
    ctr_defer_begin(&t,&g,out[0],1);
    assert(!ctr_defer.work);
    --g.n_verts;
    ++g.n_idx;
    ctr_defer_begin(&t,&g,out[0],1);
    assert(!ctr_defer.work);
    --g.n_idx;
    t.width=256;
    ctr_defer_begin(&t,&g,out[0],1);
    assert(!ctr_defer.work);
    t.width=320;
    unsigned long points=0;
    for (unsigned trial=0;trial<120;++trial) {
        ctr_late_clear();
        unsigned faces=trial%3==0 ? PICA_POLYS : 384+random_word()%(PICA_POLYS-384);
        g.n_polys=faces;
        for (unsigned j=0;j<g.n_verts;++j)
            verts[j]=(G3dVertex){.x=random_word(),.y=random_word(),.z=random_word(),
                .w=j%9 ? (s32)random_word():0,.s=random_word(),.t=random_word(),
                .r=random_word(),.g=random_word(),.b=random_word(),.ctr_perspective=1};
        for (unsigned i=0;i<faces;++i) {
            unsigned first=4*(faces-1-i);
            for (unsigned j=0;j<4;++j) {
                unsigned v=random_word()%g.n_verts;
                if (trial%5==1) v=(v%64)+(j%2 ? g.n_verts-64 : 0);
                idx[first+j]=v;
            }
            if (i%17==0) idx[first+2]=idx[first];
            polys[i]=(G3dPoly){.first=first,.count=trial%3 ? 3+(i%2) : 4,
                .teximage=i/(trial%4 ? 87:5),.attr=0x1f80c0,.pltt_base=i/463};
        }
        unsigned ends[2]={0};
        ctr_defer_begin(&t,&g,out[1],1);
        assert(ctr_defer.work);
        for (unsigned fast=0;fast<2;++fast) {
            unsigned used=0;
            memset(remap,0,sizeof remap);
            for (unsigned i=0;i<faces;) {
                float du=1.f/1024,dv=1.f/512;
                unsigned alpha=1+polys[i].teximage%31;
                unsigned next=fast ? ctr_defer_run(&g,i,du,dv,alpha,elements[1],&used,&ends[1]) : 0;
                if (!next) {
                    CtrPackRange r={0};
                    next=ctr_plain_mesh(&g,i,1,0,1,du,dv,alpha,out[fast],NULL,&r,
                                        elements[fast],remap,&used,&ends[fast]);
                }
                assert(next>i && used<=PICA_CORNERS && ends[fast]<=PICA_VERTICES);
                i=next;
            }
        }
        assert(ctr_defer.n && ends[0]==ends[1]);
        memset(t.depth,0x75,320*192*4);
        ctr_defer_seal(&g);
        if (trial%5==1) {
            /* Only the first and last blocks are used. */
            for (unsigned j=64*sizeof(G3dVertex);j<(g.n_verts-64)*sizeof(G3dVertex);++j)
                assert(((u8 *)t.depth)[j]==0x75);
        }
        memset(verts,0x37,sizeof verts);
        memset(idx,0xfe,sizeof idx);
        memset(polys,0,sizeof polys);
        if (trial%7==0) continue;
        ctr_defer_finish();
        ctr_defer_finish();
        for (unsigned k=0;k<ends[0];++k) {
            u16 a=elements[0][k],b=elements[1][k];
            assert(a<PICA_CORNERS && b<PICA_CORNERS);
            assert(!memcmp(out[0]+a,out[1]+b,sizeof(PicaVertex)));
        }
        points+=ends[0];
    }
    ctr_defer_begin(&t,&g,out[0],0);
    assert(ctr_defer_done && ctr_defer_dropped && ctr_defer_queued==ctr_defer_done+ctr_defer_dropped);
    printf("%lu indexed corners matched after GX overwrite, %u faces deferred, %u resolved, %u replaced\n",
           points,ctr_defer_queued,ctr_defer_done,ctr_defer_dropped);
    free(t.depth);
    free(t.under);
}
