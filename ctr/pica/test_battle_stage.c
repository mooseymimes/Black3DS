/* Exercise the real MCSS gatherer and the draw list shared by both eyes.
 * The synthetic actor covers non-aligned output offsets and flipped cards. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "g3d.h"
#define CTR_TEST_MONO
#include "pica/pica.h"
int pica_mono_stream;

#define CTR_LATE
#define CTR_RELAY_TEST
int ctr_bench_reference,ctr_collect=1;
unsigned ctr_late_queued,ctr_late_done,ctr_late_dropped;
unsigned ctr_quad_early,ctr_quad_late,ctr_quad_done;
#include "pica/mesh_stage.inc"

typedef int C3D_Tex;
typedef struct { float x,y,z,w; } C3D_FVec;
#include "pica/field_sun.h"
#include "batch_type.h"
static struct { unsigned n,height,packed; PicaBatch batch[512]; } scene;
static struct { unsigned draws, batch[32]; C3D_FVec offset[32],scroll[32]; } rigid;
static struct { unsigned draws; struct { unsigned batch; } draw[32]; } skin;
#include "pica/battle_stage.inc"
static float translated[6];
int pica_rigid_batch(float x,float y,float z,float w,float du,float dv)
{
    memcpy(translated,(float[]){x,y,z,w,du,dv},sizeof translated);
    return 1;
}

enum { cards=24, corners=cards*4 };
static G3dVertex v[corners];
static G3dPoly p[cards];
static u32 order[corners];
static G3dGeom g={.n_verts=corners,.n_idx=corners,.n_polys=cards,
                  .verts=v,.idx=order,.polys=p};
static PicaVertex live[corners+3],reference[corners+3];
static u16 indices[cards*6+3],ref_indices[cards*6+3],remap[corners];

static void pose(unsigned flip,int x,int y,unsigned alpha)
{
    for (unsigned i=0;i<cards;i++) {
        p[i]=(G3dPoly){4*i,4,(alpha<<16)|0xc0,0x4dcf0123,7};
        for (unsigned j=0;j<4;j++) {
            const unsigned k=i*4+j;
            order[k]=4*i+(j^((j&2)?flip:0));
            v[k]=(G3dVertex){.x=x+(int)k-96,.y=y-(int)k*4,.z=100+(int)i,
                .w=4096,.s=k*2,.t=k*3,.r=i,.g=96,.b=160};
        }
    }
}
static void compare(int stereo,float shift,unsigned alpha,int late,int expect)
{
    unsigned nv=3,ni=3;
    CtrPackRange range={0};
    memset(remap,0,sizeof remap);
    ctr_late_clear();
    pica_mono_stream=0;
    ctr_bench_reference=1;
    assert(ctr_plain_mesh(&g,0,1,1,stereo,1.f/512,1.f/256,alpha,reference,NULL,
                          &range,ref_indices,remap,&nv,&ni)==cards);
    for (unsigned i=3;i<nv;i++)
        reference[i].right_x=shift*reference[i].w;
    ctr_bench_reference=0;
    pica_mono_stream=!stereo;
    ctr_quad_stage(live,indices);
    ctr_sprint_quads.refresh_indices=expect;
    if (expect) memset(indices+3,0xcd,cards*6*sizeof *indices);
    ctr_late.active=late;
    ctr_motion.allow=1;
    ctr_motion.active=0;
    nv=ni=3;
    memset(remap,0,sizeof remap);
    assert(ctr_quad_stream(&g,0,1,1,stereo,1.f/512,1.f/256,alpha,shift,
                           live,indices,remap,&nv,&ni)==cards);
    int dx=ctr_motion.active ? (s32)ctr_motion.delta.x : 0;
    int dy=ctr_motion.active ? (s32)ctr_motion.delta.y : 0;
    assert(!!(dx||dy)==expect);
    if (expect) assert(!ctr_late.n);
    if (late==2) {
        ctr_late_clear();
        return;
    }
    ctr_late_finish();
    assert(nv==corners+3 && ni==cards*6+3);
    assert(!memcmp(indices,ref_indices,ni*sizeof(u16)));
    for (unsigned i=3;i<nv;i++) {
        PicaVertex a;
        if (stereo) a=live[i];
        else {
            PicaMonoVertex m;
            memcpy(&m,(u8 *)live+sizeof m*i,sizeof m);
            a=(PicaVertex){m.x,m.y,m.z,m.w,m.u,m.v,0,m.r,m.g,m.b,m.a};
        }
        a.x+=dx/4096.f; a.y+=dy/4096.f;
        assert(!memcmp(&a,&reference[i],sizeof a));
        for (int eye=-1;eye<=1;eye+=2)
            assert(.8f*a.x+eye*a.right_x==.8f*reference[i].x+eye*reference[i].right_x);
    }
    pica_battle_end(expect ? cards : 0,0,0,0);
}
static void motion(unsigned flip,int stereo)
{
    memset(&ctr_sprint_quads,0,sizeof ctr_sprint_quads);
    const float shift=stereo ? -.0117f : 0;
    pose(flip,0,0,31);
    compare(stereo,shift,31,0,0);
    for (int i=1;i<=80;i++) {
        pose(flip,-3*i,16*i,31);
        compare(stereo,shift,31,i%3,1);
    }
    /* Return to the exact anchor, then patch only depth and opacity.
     * A single changed UV in the final corner must defeat whole-body reuse. */
    pose(flip,0,0,31);
    compare(stereo,shift,31,0,0);
    float nearer=stereo ? -.008f : 0;
    pose(flip,0,0,13);
    compare(stereo,nearer,13,1,0);
    pose(flip,0,-512,13);
    compare(stereo,nearer,13,0,1);
    ++v[corners-1].t;
    compare(stereo,nearer,13,1,0);
    pose(flip,-256,-100,13);
    compare(stereo,nearer,13,0,0);
    pose(flip,-256,-170,13);
    v[11].y++;
    compare(stereo,nearer,13,2,0);
    compare(stereo,nearer,13,0,0);
    /* A nonrepresentable coordinate fails even if the delta is small.
     * Also reject an exact pair with a nonrepresentable delta. */
    pose(flip,80000,100,13);
    compare(stereo,nearer,13,0,0);
    pose(flip,80001,101,13);
    compare(stereo,nearer,13,0,0);
    pose(flip,50000,100,13);
    compare(stereo,nearer,13,0,0);
    pose(flip,-50000,100,13);
    compare(stereo,nearer,13,0,0);
    pose(flip,-50001,100,13);
    compare(stereo,nearer,13,0,1);
}

static void draw_list(void)
{
    C3D_Tex tex[2]={0};
    const PicaBatch base={tex,NULL,0,0x000900c0,0,6,5,PICA_WORLD};
    for (unsigned i=0;i<12;i++) {
        scene.batch[i]=base;
        scene.batch[i].attr|=i<<24;
        scene.batch[i].first=i*6;
    }
    scene.n=12;
    scene.batch[1].attr^=2u<<16;
    rigid.draws=2;
    rigid.batch[0]=3;
    rigid.batch[1]=7;
    rigid.offset[0].x=rigid.offset[1].x=.125f;
    pica_battle_end(0,0,0,0);
    assert(battle_pending==12 && scene.n==12 && rigid.batch[1]==7);
    battle_discard_list();
    battle_prepare_draw();
    assert(battle_unused==12 && scene.n==12 && rigid.batch[1]==7);
    pica_battle_end(0,0,0,0);
    battle_prepare_draw();
    battle_prepare_draw();
    assert(!battle_pending && scene.n==5 && rigid.batch[0]==1 && rigid.batch[1]==3);
    static const unsigned sizes[]={18,6,18,6,24};
    unsigned first=0;
    for (unsigned i=0;i<5;i++) {
        assert(scene.batch[i].first==first && scene.batch[i].count==sizes[i]);
        first+=sizes[i];
    }
    assert(first==12*6 && battle_fused==7);
    PicaBatch q=base; q.first=6;
    assert(battle_same_surface(&base,&q));
#define REJECT(field,value) do { PicaBatch b=q; b.field=(value); \
                                  assert(!battle_same_surface(&base,&b)); } while (0)
    REJECT(first,7); REJECT(tex,tex+1); REJECT(normal,tex); REJECT(key,3);
    REJECT(wrap,4); REJECT(cropped,PICA_BILLBOARD); REJECT(cropped,PICA_SCREEN);
    REJECT(attr,q.attr^64); REJECT(attr,q.attr^(1u<<14));
    REJECT(attr,q.attr|(1u<<11)); REJECT(attr,q.attr|(31u<<16));
#undef REJECT
    battle_discard_list();
    scene.height=384;
    scene.n=8;
    rigid.draws=6;
    for (unsigned i=0;i<8;++i) {
        scene.batch[i]=base;
        scene.batch[i].first=i*6;
        if (i<6) {
            rigid.batch[i]=i+1;
            rigid.offset[i].x=i<3 ? .5f : -.75f;
            rigid.scroll[i].y=i>=2 ? .125f : 0;
        }
    }
    scene.batch[6].tex=tex+1;
    pica_battle_end(0,0,0,0);
    battle_prepare_draw();
    assert(scene.n==6 && rigid.draws==4 && battle_shared==6);
    assert(scene.batch[1].count==12 && scene.batch[3].count==12);
    const unsigned changes[]={STEREO_TEX,STEREO_SHIFT,STEREO_SCROLL,STEREO_SHIFT,
                              STEREO_TEX,STEREO_TEX|STEREO_SHIFT|STEREO_SCROLL};
    for (unsigned i=0;i<6;i++) {
        const StereoRaster *r=stereo_raster+i;
        assert(r->changes==(changes[i] | (i ? STEREO_SAME : 0)) &&
               r->faces==3 && r->material==1 && !r->depth);
        if (i>0 && i<5) assert(rigid.batch[i-1]==i && r->slot==i);
    }
    assert(rigid.offset[1].x==.5f && rigid.offset[2].x==-.75f && rigid.scroll[1].y==.125f);
    battle_discard_list();
    assert(!stereo_plan);
    /* Skinned meshes keep independent pose boundaries. Identity rigid
     * draws on either side join ordinary draws without losing a flush. */
    memset(&rigid,0,sizeof rigid);
    scene.n=12;
    for (unsigned i=0;i<scene.n;i++) {
        scene.batch[i]=base;
        scene.batch[i].first=6*i;
    }
    rigid.draws=4;
    rigid.batch[0]=1; rigid.batch[1]=3; rigid.batch[2]=6; rigid.batch[3]=10;
    rigid.scroll[3].y=.125f;
    skin.draws=2;
    skin.draw[0].batch=4;
    skin.draw[1].batch=5;
    pica_battle_end(0,0,0,0);
    battle_prepare_draw();
    assert(stereo_plan && scene.n==6);
    assert(rigid.draws==3 && rigid.batch[0]==0 && rigid.batch[1]==3 && rigid.batch[2]==4);
    assert(skin.draw[0].batch==1 && skin.draw[1].batch==2);
    assert(scene.batch[0].count==24 && scene.batch[1].count==6 &&
           scene.batch[2].count==6 && scene.batch[3].count==24);
    assert(stereo_raster[4].changes==(STEREO_SCROLL|STEREO_SAME) &&
           stereo_raster[5].changes==(STEREO_SCROLL|STEREO_SAME));
    battle_discard_list();
    rigid.draws=skin.draws=scene.n=0;
}

static void field_list(void)
{
    /* Long field runs mix changes to lighting, scrolling, layer, texture
     * wrapping and depth. Neither eye may inherit the last draw's state. */
    C3D_Tex tex[5]={0};
    static const unsigned layers[]={PICA_WORLD,PICA_SCREEN,PICA_BILLBOARD,CTR_HAZE_BATCH};
    unsigned seed=91231,total=0,reused=0;
    const unsigned battles=battle_shared;
    for (unsigned frame=0;frame<128;frame++) {
        battle_discard_list();
        scene.n=frame==0 ? STEREO_DRAWS : 2+frame*233%(STEREO_DRAWS-1);
        scene.height=384;
        memset(&rigid,0,sizeof rigid);
        for (unsigned i=0;i<scene.n;++i) {
            seed=seed*1664525u+1013904223u;
            unsigned band=i/5;
            PicaBatch b={.tex=band%7 ? tex+(seed>>30) : NULL,
                .attr=((band%4)<<6) | ((band%6==2 ? 31u : i%31)<<16) |
                      ((band%3==1)<<14) | ((band%5==4)<<11),.first=i*6,.count=6,
                .wrap=seed&15,.cropped=layers[band%4]};
            if (b.tex && band%3==0) {
                b.normal=tex+4;
                b.key=i;
            }
            scene.batch[i]=b;
            if (i%13==frame%13) {
                unsigned j=rigid.draws++;
                rigid.batch[j]=i;
                rigid.offset[j].x=(i%3)*.5f;
                rigid.scroll[j].y=(i%2)*.25f;
            }
        }
        stereo_prepare_draw();
        stereo_prepare_draw(); /* repeat after a blocked submission */
        total+=scene.n;
        assert(stereo_plan && field_shared==total && battle_shared==battles);
        for (int eye=0;eye<2;eye++) {
            C3D_Tex *bound=NULL;
            unsigned wrap=0,j=0,faces=0,depth=0,layer=0,material=0;
            C3D_FVec zero={0},shift=zero,uv=zero;
            for (unsigned i=0;i<scene.n;i++) {
                const PicaBatch *b=scene.batch+i;
                const StereoRaster *r=stereo_raster+i;
                int fixed=j<rigid.draws && rigid.batch[j]==i;
                assert(r->slot==(fixed ? j+1 : 0));
                if (r->changes&STEREO_TEX) { bound=b->tex; wrap=b->wrap; }
                if (b->tex) assert(b->tex==bound && b->wrap==wrap);
                if (r->changes&STEREO_SHIFT) shift=fixed ? rigid.offset[j] : zero;
                if (r->changes&STEREO_SCROLL) uv=fixed ? rigid.scroll[j] : zero;
                assert(!memcmp(&shift,fixed ? rigid.offset+j : &zero,sizeof shift));
                assert(!memcmp(&uv,fixed ? rigid.scroll+j : &zero,sizeof uv));
                j+=fixed;
                if (r->changes&STEREO_SAME) {
                    assert(i && !b->normal);
                    ++reused;
                } else {
                    layer=b->cropped;
                    material=r->material; faces=r->faces; depth=r->depth;
                }
                assert(layer==b->cropped && faces==((b->attr>>6)&3));
                assert(material==(b->tex ? 1u+(layer==CTR_HAZE_BATCH) : 0u)+2u*!!b->normal);
                assert(depth==((b->attr&0x4000u) | (((b->attr>>16)&31)==31 || (b->attr&2048))));
            }
        }
    }
    assert(reused>total/2);
    battle_discard_list();
    scene.height=192;
    stereo_prepare_draw();
    assert(!stereo_plan);
    scene.height=384;
    scene.packed=1;
    stereo_prepare_draw();
    assert(!stereo_plan);
    scene.packed=0;
    scene.n=STEREO_DRAWS+1;
    stereo_prepare_draw();
    assert(!stereo_plan && field_shared==total);
    rigid.draws=scene.n=0;
    printf("%u shared field batches, %u state reuses across both eyes.\n",total,reused);
}

static void reuse_indices(void)
{
    static u16 gpu[BATTLE_INDICES+6],last[BATTLE_INDICES+6];
    unsigned held=0;
    for (unsigned f=0;f<600;f++) {
        battle_discard_list();
        unsigned polys=f%37==0 ? BATTLE_INDICES/6+1 : 204+(f/20)%4;
        unsigned n=6*polys;
        u16 *dst=pica_battle_indices(gpu,polys);
        assert((dst==gpu)==(n>BATTLE_INDICES));
        for (unsigned i=0;i<n;i++) dst[i]=i%677;
        if (f%14==1) dst[n-1]^=37;
        if (f%14==8) dst[133]^=11;
        if (dst==gpu) continue;
        memcpy(last,dst,n*sizeof *dst);
        if (f%7==2) { memset(dst,0x55,n*sizeof *dst); continue; }
        unsigned same=battle_commit_indices(gpu,n);
        if (same==n) ++held;
        assert(!memcmp(gpu,last,n*sizeof *dst));
    }
    assert(held>250 && battle_index_kept>battle_index_total*4/5);
    printf("%u complete index streams resident, %u of %u indices reused.\n",
           held,battle_index_kept,battle_index_total);
}

static void retained_strip(void)
{
    ctr_motion.allow=0;
    static u16 gather[corners];
    unsigned held=0,late=0;
    for (unsigned frame=0;frame<420;frame++) {
        int stereo=!!(frame&32);
        pose(0,frame/9,frame/37,31);
        for (unsigned i=0;i<corners;i++) gather[i]=(i*11+5)%corners;
        if (frame%13==6) v[1].b++;
        unsigned alpha=frame%11==1 ? 7 : 31;
        float du=frame%17 ? .125f : .25f;
        ctr_late_clear();
        pica_mono_stream=0;
        ctr_plain_vertices(reference,v,gather,corners,du,.25f,alpha,stereo);
        pica_mono_stream=!stereo;
        ctr_battle_vertices_begin(1,live);
        ctr_late.active=frame%3!=1;
        ctr_plain_run(live,3,v,gather,corners,du,.25f,alpha,stereo,1);
        held+=ctr_battle_vertices.kept;
        late+=ctr_battle_vertices.deferred;
        memset(v,0xe4,sizeof v);
        if (frame%9==3) continue;
        ctr_late_finish();
        for (unsigned i=0;i<corners;i++) {
            const u8 *actual=(u8 *)pica_at(live,i+3);
            assert(!memcmp(actual,reference+i,24));
            assert(!memcmp(actual+pica_stride()-4,&reference[i].r,4));
            if (stereo) assert(!memcmp(actual+24,&reference[i].right_x,4));
        }
    }
    assert(held && late);
    printf("%u retained indexed vertices, %u deferred, 420 source replacements.\n",held,late);
}
static void animated_mesh(int indexed,int stereo)
{
    const float du=1.f/512,dv=1.f/1024;
    memset(&ctr_battle_vertices,0,sizeof ctr_battle_vertices);
    memset(&ctr_sprint_quads,0,sizeof ctr_sprint_quads);
    battle_discard_list();
    for (int frame=0;frame<=64;frame++) {
        pose(1,3*frame,-7*frame,31);
        for (unsigned j=0;j<cards;j++) p[j].teximage=0x19c300b0;
        for (unsigned j=0;j<corners;j++) {
            v[j].ctr_perspective=1;
            v[j].z+=13*frame; v[j].w+=5*frame;
            v[j].s-=15*frame; v[j].t+=11*frame;
            if (indexed) order[j]=(j*11+5)%corners;
        }
        /* General gather, then the cached path on the same geometry. */
        ctr_late_clear();
        ctr_bench_reference=1;
        ctr_battle_vertices.allow=0;
        pica_mono_stream=0;
        unsigned nv=0,ni=0;
        CtrPackRange range={0};
        memset(remap,0,sizeof remap);
        assert(ctr_plain_mesh(&g,0,1,0,stereo,du,dv,31,reference,NULL,
                              &range,ref_indices,remap,&nv,&ni)==cards);
        ctr_bench_reference=0;
        pica_mono_stream=!stereo;
        nv=ni=0;
        memset(remap,0,sizeof remap);
        battle_discard_list();
        ctr_battle_vertices_begin(1,live);
        ctr_quad_stage(live,indices);
        ctr_sprint_quads.refresh_indices=frame&1;
        if (frame&1) memset(indices,0xac,sizeof indices);
        ctr_late.active=!(frame%3);
        ctr_motion.allow=1;
        ctr_motion.active=0;
        if (!frame) memset(live,0x5a,sizeof live);
        assert(ctr_plain_mesh(&g,0,1,0,stereo,du,dv,31,live,NULL,
                              &range,indices,remap,&nv,&ni)==cards);
        assert(nv==corners && ni==6*cards);
        assert(ctr_motion.active==!!frame);
        if (!frame) {
            /* A delayed swap must leave linear RAM untouched. */
            for (unsigned j=0;j<sizeof live;j++) assert(((u8 *)live)[j]==0x5a);
            memset(translated,0,sizeof translated);
        } else {
            assert(!ctr_late.n && ctr_motion_bind(du,dv));
            assert(translated[2]==(13-5)*frame/8192.f);
        }
        memset(v,0xcd,sizeof v);
        pica_battle_end(0,0,0,ctr_battle_vertices.prefix);
        if (frame%5==3) continue;
        ctr_late_finish();
        assert(battle_flush_start(nv,0)==(frame ? nv : 0));
        assert(!memcmp(ref_indices,indices,ni*sizeof *indices));
        for (unsigned j=0;j<nv;j++) {
            const u8 *actual=(u8 *)pica_at(live,j);
            float pos[6];
            memcpy(pos,actual,sizeof pos);
            for (unsigned k=0;k<6;k++) pos[k]+=translated[k];
            assert(!memcmp(pos,reference+j,sizeof pos));
            assert(!memcmp(actual+pica_stride()-4,&reference[j].r,4));
            if (stereo) assert(!memcmp(actual+24,&reference[j].right_x,4));
        }
    }
}

static void safety_checks(void)
{
    CtrRawVertex a={.x=12,.y=51,.w=4096,.perspective=1};
    G3dVertex b={.x=13,.y=52,.w=4100,.ctr_perspective=1};
    assert(!ctr_motion_begin(&a,&b,.125f,.25f,.011f)); /* shifted W */
    b.w=-100;
    assert(ctr_motion_begin(&a,&b,.125f,.25f,0));
    assert(!ctr_motion_corner(&a,&b,1)); /* behind camera */
    b.w=4100; b.t=32768;
    assert(ctr_motion_begin(&a,&b,.125f,.25f,0));
    assert(!ctr_motion_corner(&a,&b,1));
    b.t=31;
    assert(!ctr_motion_begin(&a,&b,.125f,.21f,0));
    b.z=65537; a.z=65530;
    assert(ctr_motion_begin(&a,&b,.125f,.25f,0));
    assert(!ctr_motion_corner(&a,&b,1));
    a.z=INT32_MAX; b.z=INT32_MIN;
    assert(ctr_motion_begin(&a,&b,.125f,.25f,0));
    assert(!ctr_motion_corner(&a,&b,1));

    /* A dropped partial rewrite invalidates its suffix for the next
     * display. A failed stage invalidates even a clean prefix. */
    battle_discard_list();
    pica_battle_end(0,0,0,32);
    battle_discard_list();
    pica_battle_end(0,0,0,96);
    assert(battle_flush_start(96,0)==32);
    battle_discard_list();
    assert(battle_flush_start(96,7)==7);
    battle_discard_list();
    pica_battle_end(0,0,0,96);
    assert(battle_flush_start(96,0)==0);
}

int main(void)
{
    for (int stereo=0;stereo<=1;stereo++)
        for (unsigned flip=0;flip<=1;flip++) motion(flip,stereo);
    assert(battle_translated==4*55*cards);
    draw_list();
    field_list();
    reuse_indices();
    retained_strip();
    for (int indexed=0;indexed<=1;indexed++)
        for (int stereo=0;stereo<=1;stereo++) animated_mesh(indexed,stereo);
    safety_checks();
    puts("256 moving mesh stages checked, including UV, Z-W, deferred sources and flush boundaries.");
    printf("%u translated cells with exact vertices for both eyes, %u draws fused, "
           "11 material and state boundaries checked.\n",battle_translated,battle_fused);
}
