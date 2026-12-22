/* The real decoder builds both the CPU clip positions and the GPU palette. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "gx.c"
#define CTR_TEST_MONO
#include "pica/pica.h"
int pica_mono_stream;

#define CTR_SKIN
#define CTR_JOINT
#define FULL_VIEWPORT 0xbfff0000u
#define bw_io_read32(reg) 0
#define hw3d_env(name) 0
static struct { G3dGx gx; G3dGeom geom; G3dLight light; u32 viewport,vtx_adjusted; } g_hw;
static struct { int on; } g_tr;
static int g_scale=1,g_skip_raster,g_snap_on,ctr_collect=1;
static unsigned ctr_skin_points,ctr_skin_reused,g_lookup_hash;
static void ctr_skin_materialize(void);
static void ctr_skin_invalidate(void);
static const G3dTexture *lookup(void *unused,u32 poly) { return NULL; }
#include "mesh.inc"

static PicaVertex points[24];
static u16 indices[36];
int pica_skin_available(void) { return 1; }

int pica_skin_batch(const int *pose,unsigned count,int depth)
{
    assert(count==3 && depth==-2048);
    for (unsigned i=0;i<24;++i) {
        const PicaVertex *p=points+i;
        PicaVertex object;
        if (pica_mono_stream) {
            PicaMonoVertex m;
            memcpy(&m,(const u8 *)points+i*sizeof m,sizeof m);
            object=(PicaVertex){m.x,m.y,m.z,1,m.u,m.v,m.w,m.r,m.g,m.b,m.a};
            p=&object;
        }
        const G3dVertex *v=g_hw.geom.verts+i;
        assert(p->right_x==3*(i/8) && p->a==31);
        const int *c=pose+16*(i/8);
        for (unsigned k=0;k<4;++k) {
            float dot=p->x*c[k]+p->y*c[k+4]+p->z*c[k+8]+c[k+12];
            assert(floorf(dot)==(k==0?v->x:k==1?v->y:k==2?v->z:v->w));
        }
        assert(v->z-v->w==depth);
    }
    return 1;
}

static void draw(int frame,int reject)
{
    u32 words[100]={0x222040,1,0x7fff,0x00100020};
    unsigned n=4;
    for (unsigned i=0;i<24;++i) {
        if (i==8 || i==16) {
            words[n++]=0x14; words[n++]=i==8 ? 1 : 31;
        }
        words[n++]=0x23;
        words[n++]=((i&2)<<26)|((i&1)<<10);
        words[n++]=0xf000;
    }
    words[n++]=0x41;
    G3dGx *gx=&g_hw.gx;
    G3dGeom *g=&g_hw.geom;
    g_hw.viewport=FULL_VIEWPORT;
    g_hw.vtx_adjusted=g->n_verts=g->n_idx=g->n_polys=0;
    g3d_gx_init(gx,g);
    G3dMtx m;
    g3d_mtx_identity(&m);
    m.m[10]=-4096+(reject==1);
    m.m[11]=-4096;
    m.m[14]=-2048;
    m.m[15]=0;
    g3d_mtx_stack_set_mode(&gx->mtx,G3D_MTX_MODE_PROJECTION);
    g3d_mtx_stack_load(&gx->mtx,&m);
    g3d_mtx_stack_set_mode(&gx->mtx,G3D_MTX_MODE_POSVEC);
    for (int i=0;i<3;++i) {
        g3d_mtx_identity(&m);
        m.m[12]=frame+i*30;
        m.m[1]=i*512;
        m.m[14]=-8192;
        g3d_mtx_stack_load(&gx->mtx,&m);
        if (i) g3d_mtx_stack_store(&gx->mtx,i==1 ? 1 : 31);
    }
    gx->poly_attr_pending=0x1f00c0;
    gx->teximage=3u<<26;
    assert(ctr_mesh_submit(words,n));
    assert(g->n_verts==24 && g->n_polys==6 && !ctr_skin.n);
    g3d_mtx_stack_init(&gx->mtx);
    assert(ctr_joint_begin()==(reject!=1));
    if (reject==2) --g->n_polys;
    if (reject==3) g->polys[1].pltt_base++;
    if (reject==4) g->idx[5]=25;
    u32 at=0,used=0,end=0;
    int id=ctr_joint_stage(g,&at,points,indices,&used,&end,.125f,.25f);
    if (reject) assert(!id && !used && !end && !at);
    else {
        assert(id && used==24 && end==36 && at==6);
        assert(ctr_joint_bind(id));
        for (unsigned i=0;i<36;++i) {
            const unsigned order[]={0,1,2,0,2,3};
            assert(indices[i]==4*(i/6)+order[i%6]);
        }
    }
    ctr_skin_finish(1);
}

int main(void)
{
    g_hw.geom.cap_verts=32;
    g_hw.geom.verts=calloc(32,sizeof(G3dVertex));
    assert(g_hw.geom.verts);
    for (unsigned i=0;i<120;++i) draw(i,0);
    assert(ctr_skin_points==120*24 && ctr_skin_reused==119*24);
    for (unsigned i=1;i<5;++i) draw(120+i,i);
    draw(125,0);
    assert(ctr_skin_reused==119*24);
    for (int i=0;i<40;i++) {
        pica_mono_stream=(i&2)==0;
        unsigned before=ctr_skin_reused;
        draw(126+i,0);
        assert(ctr_skin_reused==before+(i&1)*24);
    }
    fx32 coefficients[16]={0};
    coefficients[0]=4097; coefficients[12]=1;
    assert(!ctr_joint_exact(coefficients,0xffff));
    coefficients[0]=4096;
    assert(ctr_joint_exact(coefficients,0xffff));
    g3d_geom_free(&g_hw.geom);
    free(ctr_mesh_pool);
    puts("Checked three-matrix poses, 20 mono/stereo changes, reuse, exactness and fallback guards.");
}
