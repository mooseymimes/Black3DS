/* Supply two decoded opaque meshes to the production FIFO allocator and
 * staging loop. Only a flush changes the simulated GPU vertex memory. */
#define CTR_RIGID
#define CTR_SKIN
typedef struct { u32 generation; void *offsets; } FloorLight;
typedef struct { unsigned count; FloorLight *lighting; } CtrMesh;
static struct { unsigned n; } ctr_skin;
static unsigned ctr_rigid_points,ctr_rigid_reused,ctr_extra_points,ctr_extra_hits,ctr_extra_scroll;
#include "system/fifo/rigid.inc"
#define ctr_skin_stage(...) 1
#define ctr_joint_begin() 0
#define ctr_joint_stage(...) 0
#define ctr_joint_bind(...) 0
static PicaVertex gpu_floor[PICA_CORNERS];
static unsigned floor_uploads,floor_draws;
static float floor_offset[2][6];

int pica_rigid_available(void) { return 1; }
void pica_rigid_flush(unsigned first,unsigned count)
{
    assert(first>=CTR_RIGID_BASE && first+count<=PICA_CORNERS);
    memcpy(pica_at(gpu_floor,first),pica_at(buffer_f,first),count*pica_stride());
    ++floor_uploads;
}

int pica_rigid_batch(float x,float y,float z,float w,float du,float dv)
{
    assert(batches==floor_draws+1 && floor_draws<2);
    memcpy(floor_offset[floor_draws++],(float[]){x,y,z,w,du,dv},6*sizeof(float));
    return 1;
}

static inline int pica_stage(G3dTarget *,unsigned,unsigned,unsigned,int,int);
static void test_resident_floor(void)
{
    enum { corners=120, half=corners/2 };
    G3dVertex v[corners];
    G3dPoly polys[corners/4];
    u32 index[corners];
    G3dTarget target={.width=320,.height=192};
    g_hw.geom=(G3dGeom){.verts=v,.n_verts=corners,.polys=polys,.n_polys=corners/4,
                         .idx=index,.n_idx=corners};
    FloorLight light={1,v};
    CtrMesh mesh[2]={{half,&light},{half,&light}};
    ctr_rigid_invalidate();
    battle_loaded=1;
    enable_mono=1;
    for (unsigned frame=0;frame<256;frame++) {
        int views=1+(frame>=128);
        int scroll=frame%101;
        const fx32 pose[]={frame,-3*(int)frame,frame*2,0};
        const fx32 uv[16]={[0]=4096,[5]=4096,[12]=frame*4096,[13]=scroll*4096};
        const unsigned resident=frame%128==127 ? 0 : frame%128==63 ? 1 : 2;
        ctr_rigid_reset();
        if (resident) ctr_rigid_record(mesh,0,pose);
        if (resident==2) ctr_rigid_candidate(mesh+1,half,pose,uv);
        for (unsigned i=0;i<corners;i++) {
            v[i]=(G3dVertex){.x=pose[0]+(int)i-51,.y=pose[1],.z=pose[2],.w=8192,
                .s=i*16+(i>=half ? frame : 0),
                /* Only the first mesh touches T=64. The second portion
                 * still requires clamping, even on a resident miss. */
                .t=i>=half ? 1224+8*(i-half)+scroll : ((i&1) ? 2048 : 1024),
                .r=i,.b=7,.ctr_perspective=1};
            index[i]=i;
            if (!(i&3)) polys[i/4]=(G3dPoly){i,4,0x081f0081,0x51b31040,6};
        }
        floor_draws=0;
        assert(pica_stage(&target,0,32767,0,views,0)==1);
        assert(batches==(resident ? 2 : 1) && nindices==180);
        assert(pica_count==corners-resident*half && floor_draws==resident);
        for (unsigned i=0;i<batches;i++) assert(batch_wrap[i]==1);
        for (unsigned i=0;i<nindices;i++) {
            const unsigned corner[]={0,1,2,0,2,3};
            const G3dVertex *src=v+4*(i/6)+corner[i%6];
            unsigned at=index_buffer[i];
            const int gpu=i/(6*(half/4))<resident;
            assert(at<PICA_CORNERS && gpu==(at>=CTR_RIGID_BASE));
            PicaVertex out=test_point(gpu ? gpu_floor : buffer_f,at);
            if (gpu) {
                const float *d=floor_offset[i/(6*(half/4))];
                out.x+=d[0]; out.y+=d[1]; out.z+=d[2];
                out.w+=d[3]; out.u+=d[4]; out.v+=d[5];
            }
            assert(out.x==src->x/4096.f && out.y==src->y/4096.f);
            assert(out.z==(src->z-src->w)/8192.f && out.w==src->w/4096.f);
            assert(out.u==src->s/1024.f && out.v==1.f-(src->t-1024)/1024.f);
            assert(out.right_x==(views==2) && out.r==src->r && out.b==7 && out.a==31);
        }
    }
    assert(floor_uploads==4);
    enable_mono=0;
    puts("Battle floor, 46080 indexed corners, four mesh uploads, mono/stereo and partial fallback.");
    ctr_rigid_invalidate();
    g_hw.geom=(G3dGeom){0};
    battle_loaded=0;
}
