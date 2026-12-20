/* gcc -Ictr -std=c11 -O1 -Wall -Wextra -no-pie -fsanitize=address,undefined \
 *   ctr/system/fifo/test_instances.c -o /tmp/black3ds-instances && /tmp/black3ds-instances
 * The simulated GPU sees only explicitly flushed vertices. Check each
 * placement after the last draw has been staged to detect overwrites. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "pica/pica.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef unsigned u32;
_Static_assert(sizeof(u32)==4,"32-bit GX words");
typedef int32_t s32,fx32;
typedef int64_t s64;
typedef struct { u32 generation; void *offsets; } Light;
typedef struct { unsigned count; Light *lighting; } CtrMesh;
typedef struct { s32 x,y,z,w,s,t; u8 r,g,b,ctr_perspective; } G3dVertex;
typedef struct { u32 first,count,attr,teximage,pltt_base; } G3dPoly;
typedef struct { G3dVertex *verts; G3dPoly *polys; u32 *idx,n_polys; } G3dGeom;
static struct { unsigned n; } ctr_skin;
static unsigned ctr_rigid_points,ctr_gpu_points,ctr_rigid_reused,ctr_collect=1;
static unsigned ctr_extra_points,ctr_extra_hits,ctr_extra_scroll;
#include "rigid.inc"

static PicaVertex buffer[PICA_CORNERS],gpu[PICA_CORNERS];
static G3dVertex vertices[PICA_CORNERS];
static G3dPoly polygons[PICA_POLYS];
static u32 indices[PICA_CORNERS];
static u16 elements[PICA_VERTICES];
static G3dGeom scene={vertices,polygons,indices,0};
static Light light[64];
static CtrMesh meshes[64];
static u32 uploads,checks,cursor,placements;

int pica_rigid_available(void) { return 1; }
void pica_rigid_flush(unsigned base,unsigned count)
{
    assert(base>=CTR_RIGID_BASE && base+count<=PICA_CORNERS);
    memcpy(gpu+base,buffer+base,count*sizeof(*gpu));
    ++uploads;
}

static void begin(void)
{
    ctr_rigid_reset();
    scene.n_polys=uploads=cursor=placements=0;
}

static void instance(unsigned id,int shift,int scroll)
{
    CtrMesh *m=meshes+id;
    const fx32 pose[]={shift,2*shift,shift/4,0};
    const fx32 uv[16]={[0]=4096,[5]=4096,[12]=scroll*4096};
    if (scroll) ctr_rigid_candidate(m,cursor,pose,uv);
    else ctr_rigid_record(m,cursor,pose);
    assert(++placements<=CTR_RIGID_SPANS);
    for (u32 j=0;j<m->count;j++,cursor++) {
        vertices[cursor]=(G3dVertex){(s32)j+pose[0],pose[1],pose[2],8192,
            (s32)j+scroll,17,(u8)id,(u8)j,(u8)light[id].generation,1};
        indices[cursor]=cursor;
        if (!(j%3))
            polygons[scene.n_polys++]=(G3dPoly){.first=cursor,.count=3,.teximage=id};
    }
}

static void submit(int stereo)
{
    assert(ctr_rigid_begin(scene.n_polys));
    assert(ctr_rigid.n==placements);
    /* No stale range can alias a newly reserved range. */
    for (u32 mask=ctr_rigid.valid;mask;mask&=mask-1) {
        const CtrResident *a=ctr_rigid.gpu+__builtin_ctz(mask);
        for (u32 rest=mask&(mask-1);rest;rest&=rest-1) {
            const CtrResident *b=ctr_rigid.gpu+__builtin_ctz(rest);
            assert(a->slot+a->mesh->count<=b->slot || b->slot+b->mesh->count<=a->slot);
        }
    }
    u32 at=0,end=0,starts[CTR_RIGID_SPANS+1];
    float translation[CTR_RIGID_SPANS][6];
    for (u32 i=0;i<placements;++i) {
        starts[i]=end;
        assert(ctr_rigid_stage(&scene,&at,buffer,elements,&end,1.f/1024,1.f/512,
                               stereo,translation[i]));
    }
    starts[placements]=end;
    assert(at==scene.n_polys && end==cursor);
    for (u32 i=0;i<placements;++i) {
        const float *d=translation[i];
        for (u32 n=starts[i];n<starts[i+1];++n) {
            assert(elements[n]>=CTR_RIGID_BASE && elements[n]<PICA_CORNERS);
            const PicaVertex *o=gpu+elements[n];
            const G3dVertex *v=vertices+n;
            assert((o->x+d[0])*4096==v->x && (o->y+d[1])*4096==v->y);
            assert((o->z+d[2])*8192==v->z-v->w && (o->w+d[3])*4096==v->w);
            assert((o->u+d[4])*1024==v->s && (1-o->v-d[5])*512==v->t);
            assert(o->right_x==stereo);
            assert(o->r==v->r && o->g==v->g && o->b==v->b && o->a==31);
            ++checks;
        }
    }
}

int main(void)
{
    for (unsigned i=0;i<64;++i) {
        light[i]=(Light){1,light};
        meshes[i]=(CtrMesh){i<32 ? 192 : 96+(i%12)*12,light+i};
    }
    ctr_rigid_invalidate();
    begin();
    for (int i=0;i<32;++i) instance(0,i*101,i);
    submit(1);
    assert(uploads==1 && ctr_rigid.next==CTR_RIGID_BASE+192);
    begin();
    for (int i=0;i<32;++i) instance(i,100,0);
    submit(1);
    assert(uploads==31);
    begin();
    for (int i=31;i>=0;i-=2) instance(i,60,0);
    submit(1);
    assert(!uploads);
    begin();
    for (int i=31;i>=0;--i) instance(i,120,0);
    submit(1);
    assert(!uploads);
    ++light[3].generation;
    begin();
    instance(3,5,0);
    instance(3,20,0);
    assert(ctr_rigid_begin(scene.n_polys));
    u32 at=0,end=0;
    float move[6];
    assert(ctr_rigid_stage(&scene,&at,buffer,elements,&end,1,1,1,move) && uploads==1);
    /* A late texture change cannot replace an already queued instance. */
    assert(!ctr_rigid_stage(&scene,&at,buffer,elements,&end,1,2,1,move));
    assert(end==192 && at==64 && uploads==1);
    /* Vary the visible set and basis until the tail repeatedly fragments.
     * Random layouts use at most 24*228 vertices before deduplication. */
    u32 seed=17;
    for (int frame=0;frame<1024;++frame) {
        begin();
        ++light[frame&63].generation;
        for (int i=0;i<24;++i) {
            seed=seed*1664525u+1013904223u;
            instance(seed>>26,(s32)(seed&4095)-2048,(seed>>13)&3);
        }
        submit((frame/23)&1);
    }
    assert(!ctr_rigid_begin(CTR_RIGID_BASE/4+1) && !ctr_rigid.valid);
    printf("32 placements in one upload, hidden/reordered draws retained, %u corners matched.\n",checks);
}
