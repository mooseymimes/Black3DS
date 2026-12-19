#pragma once
#include "system/crest.h"
#include "system/cadence.h"
#include "system/tempo.h"
#if defined(CTR_CELL_REFERENCE) || defined(CTR_FIFO_REFERENCE) || defined(BLACK3DS_GX_DEBUG)
#define CTR_CELL_ACTIVE 0
#elif defined(CTR_BENCHMARK) && !defined(CTR_RELAY_COMPARE)
extern int ctr_bench_reference;
#define CTR_CELL_ACTIVE (!ctr_bench_reference)
#else
#define CTR_CELL_ACTIVE 1
#endif

/* MCSS always uses the same four local vertices. Keep just the inputs
 * that differ between cells instead of rebuilding a list of GX writes. */
typedef struct {
    int x,y,width,height,tx,ty,sx,sy,sin,cos;
    unsigned depth,flip,shadow,attr,palette,shadow_attr,shadow_palette,uv[4];
} CtrCellDraw;
int ctr_cell_draw(const CtrCellDraw *cell);
int ctr_cell_ortho(unsigned near_range);
int ctr_cell_camera(const void *position,const void *up,const void *target,void *matrix,int store);

typedef struct {
    int tx,ty,sx,sy,s,c;
    int x,y,z,rx_s,rx_c,rz_s,rz_c;
} CtrPoseSetup;
int ctr_pose_setup(const CtrPoseSetup *pose,int shadow);

/* The high byte holds the number of port writes, including the dummy
 * word sent to END. Storage is stack local and bounded by patch.py. */
typedef struct { unsigned count, words[144]; } CtrCellPacket;
int ctr_cell_submit(const unsigned *words, unsigned count);
static inline void ctr_cell_single(CtrCellPacket *p,unsigned op,unsigned x)
{
    unsigned *w=p->words+p->count;
    w[0]=0x100|op; w[1]=x;
    p->count+=2;
}
static inline void ctr_cell_vertex(CtrCellPacket *p,unsigned xy)
{
    unsigned *w=p->words+p->count;
    w[0]=0x223; w[1]=xy; w[2]=0;
    p->count+=3;
}
static inline void ctr_cell_three(CtrCellPacket *p,unsigned op,unsigned x,unsigned y,unsigned z)
{
    unsigned *w=p->words+p->count;
    w[0]=0x300|op; w[1]=x; w[2]=y; w[3]=z;
    p->count+=4;
}
static inline void ctr_cell_rotation(CtrCellPacket *p,unsigned s,unsigned c)
{
    unsigned *w=p->words+p->count;
    w[0]=0x91a; w[1]=c; w[2]=s; w[3]=0;
    w[4]=0u-s; w[5]=c; w[6]=0; w[7]=0; w[8]=0; w[9]=4096;
    p->count+=10;
}
