/* A packed placed-object visibility test always loads a fresh base and
 * Y transform, pushes the product, scales the box and tests it. Repeated
 * placements often have the same camera for several consecutive swaps.
 * The game reads the result before it issues POP, so reproduce both the
 * pushed and the scaled matrices, including the lazy clip-cache state. */
#include "system/relay.h"
#include "system/cadence.h"
#include "system/stridepan.h"
#define CTR_RELAY_PLACEMENT 1
typedef struct {
    fx32 corner[4],lo[4],hi[4];
} CtrPlacementBox;
typedef struct {
    u32 words[33];
    G3dMtx proj,placed,scaled,clip;
    u32 generation,wide,result,valid;
    CtrPlacementBox box;
    int bounds;
} CtrPlacement;

/* A pan changes only LOAD43's final row. MTX_MULT_4x3 adds that
 * translation after shifting the dot product, and SCALE leaves row 3
 * alone. Wrap at the same point as the DS matrix arithmetic. Reproject
 * the absolute position to avoid losing the low bits of a moving edge. */
static void ctr_placement_pan(CtrPlacement *c,const u32 *words)
{
    fx32 *p=c->placed.m+12, *q=c->clip.m+12;
    for (unsigned i=0;i<3;++i) {
        u32 delta=words[9+i]-c->words[9+i];
        c->words[9+i]=words[9+i];
        p[i]=c->scaled.m[12+i]=(fx32)((u32)p[i]+delta);
    }
    g3d_mtx_xform(&c->proj,p[0],p[1],p[2],q,q+1,q+2,q+3);
    fx32 kx,ky,sx=g3d_mtx_view_shift();
    g3d_mtx_view_scale(&kx,&ky);
    if (kx!=FX32_ONE || ky!=FX32_ONE || sx) {
        q[0]=(fx32)((u32)FX_MUL(q[0],kx)+(u32)FX_MUL(q[3],sx));
        q[1]=FX_MUL(q[1],ky);
    }
}

/* Compute the range of each component across all eight corners before
 * adding the changing clip translation. Choose the endpoint separately
 * for each edge, then shift once, as in g3d_mtx_xform. This is only
 * needed the first time a cached placement moves. */
static int ctr_placement_bounds(CtrPlacementBox *b,const fx32 *m,const u32 *par)
{
    const s32 x=sx16(par[0]),y=sx16(par[0]>>16),z=sx16(par[1]);
    const s32 w=sx16(par[1]>>16),h=sx16(par[2]),d=sx16(par[2]>>16);
    for (unsigned i=0;i<4;++i) {
        s64 a=(s64)x*m[i]+(s64)y*m[4+i]+(s64)z*m[8+i];
        s64 dx=(s64)w*m[i],dy=(s64)h*m[4+i],dz=(s64)d*m[8+i];
        s64 lo=(a+(dx<0 ? dx : 0)+(dy<0 ? dy : 0)+(dz<0 ? dz : 0))>>FX32_SHIFT;
        s64 hi=(a+(dx>0 ? dx : 0)+(dy>0 ? dy : 0)+(dz>0 ? dz : 0))>>FX32_SHIFT;
        if (lo<INT32_MIN || hi>INT32_MAX) return -1;
        b->corner[i]=(fx32)(a>>FX32_SHIFT);
        b->lo[i]=(fx32)lo;
        b->hi[i]=(fx32)hi;
    }
    return 1;
}

/* The first corner is the first vertex of face zero. If it is inside,
 * it survives every clip plane. Otherwise reject only when an entire
 * interval lies outside one plane. Widening truncates toward zero, so
 * the outside threshold is (W+1)*163 before the division. */
static int ctr_placement_visible(CtrPlacement *c)
{
    CtrPlacementBox *b=&c->box;
    const fx32 *t=c->clip.m+12;
    if (!c->bounds) c->bounds=ctr_placement_bounds(b,c->clip.m,c->words+30);
    if (c->bounds<0) return -1;
    const s64 w=(s32)((u32)t[3]+(u32)b->corner[3]);
    const s64 x=(s32)((u32)t[0]+(u32)b->corner[0]);
    const s64 y=(s32)((u32)t[1]+(u32)b->corner[1]);
    const s64 z=(s32)((u32)t[2]+(u32)b->corner[2]);
    const int factor=c->wide ? CTR_WIDTH/2+3 : 128;
    if (y>=-w && y<=w && z>=-w && z<=w &&
        x*128>-(w+1)*factor && x*128<(w+1)*factor) return 1;
    fx32 lo[4],hi[4];
    for (unsigned i=0;i<4;++i)
        if (__builtin_add_overflow(b->lo[i],t[i],lo+i) ||
            __builtin_add_overflow(b->hi[i],t[i],hi+i)) return -1;
    const s64 limit=hi[3];
    if (limit<0 || lo[1]>limit || hi[1]<-limit || lo[2]>limit || hi[2]<-limit ||
        (s64)lo[0]*128>=(limit+1)*factor || (s64)hi[0]*128<=-(limit+1)*factor) return 0;
    return -1;
}

/* In POSVEC, LOAD43 initializes both matrices to the same affine base.
 * MULT43 premultiplies them by the same affine placement. Evaluate the
 * nine rotation and three translation entries once. The implicit last
 * column is exact, and the base translation is added after truncation. */
static inline void ctr_placement_product(G3dMtxStack *st,const u32 *words)
{
    fx32 *v=st->vec.m;
    for (unsigned row=0;row<4;row++) {
        const fx32 x=words[12+3*row],y=words[13+3*row],z=words[14+3*row];
        for (unsigned i=0;i<3;i++) {
            const s64 dot=(s64)x*(fx32)words[i]+(s64)y*(fx32)words[3+i]+(s64)z*(fx32)words[6+i];
            v[4*row+i]=(fx32)((u32)(dot>>FX32_SHIFT)+(row==3 ? words[9+i] : 0u));
        }
        v[4*row+3]=row==3 ? FX32_ONE : 0;
    }
    st->pos=st->vec;
    st->clip_dirty=1;
    g_hw.gx.commands+=2;
}

/* The visibility packet's BEGIN and END are adjacent and the caller
 * excludes pending batches. They latch attributes but emit no geometry. */
static inline void ctr_placement_attributes(const u32 *words)
{
    if (CTR_CADENCE_ACTIVE) {
        G3dGx *gx=&g_hw.gx;
        gx->poly_attr=gx->poly_attr_pending=words[28];
        gx->begin_mode=words[29]&3u;
        gx->batch_first=gx->out ? gx->out->n_verts : 0;
        gx->batch_count=0;
        gx->commands+=3;
    } else {
        exec(0x29,words+28);
        exec(0x40,words+29);
        exec(0x41,NULL);
    }
}

static int ctr_relay_placement(const u32 *words)
{
    G3dMtxStack *st=&g_hw.gx.mtx;
    if (st->mode!=G3D_MTX_MODE_POSVEC || g_hw.gx.batch_open || !g_hw.in_list ||
        st->sp>=G3D_POS_STACK_DEPTH-1 || g_tr.on || g_snap_on) return 0;
    /* Repeated meshes can have identical scales and bounds. Distinguish
     * their placement translations before comparing the complete key. */
    static CtrPlacement slots[64][2];
    static u8 victim[64];
    u32 hash=words[21]+3u*words[22]+7u*words[23]+13u*words[12];
    unsigned bucket=(hash*0x9e3779b9u)>>26;
    const u32 generation=g3d_mtx_view_scale_generation();
    const u32 wide=!!eidos3ds_wide;
    if (ctr_collect) ++ctr_place_tests;
    for (unsigned i=0;i<2;i++) {
        CtrPlacement *c=&slots[bucket][i];
        if (!c->valid || generation!=c->generation || wide!=c->wide) continue;
        const int pan=CTR_STRIDEPAN_ACTIVE && (words[9]!=c->words[9] ||
                      words[10]!=c->words[10] || words[11]!=c->words[11]);
        if (pan) {
            if (memcmp(c->words,words,9*sizeof(u32)) ||
                memcmp(c->words+12,words+12,21*sizeof(u32))) continue;
        } else if (memcmp(c->words,words,sizeof c->words)) continue;
        if (memcmp(&c->proj,&st->proj,sizeof st->proj)) continue;
        victim[bucket]=i^1;
        if (pan) ctr_placement_pan(c,words);
        /* LOAD43 in POSVEC mode initializes both matrices identically,
         * MULT43 transforms them identically and SCALE only changes pos. */
        st->pos=st->vec=c->placed;
        exec(0x11,NULL);
        st->pos=c->scaled;
        st->clip=c->clip;
        st->clip_dirty=0;
        st->view_gen=generation;
        g_hw.gx.commands+=3;
        ctr_placement_attributes(words);
        if (ctr_collect) ++ctr_place_hits;
        int result=pan ? ctr_placement_visible(c) : (int)c->result;
        if (result<0) {
            exec(0x70,words+30);
            c->result=g_hw.box_result;
        } else {
            c->result=g_hw.box_result=(u32)result;
            if (ctr_collect) { ++ctr_block_tests; ++ctr_block_hits; }
        }
        goto finished;
    }
    CtrPlacement *c=&slots[bucket][victim[bucket]];
    victim[bucket]^=1;
    if (CTR_CADENCE_ACTIVE) ctr_placement_product(st,words);
    else {
        exec(0x17,words);
        exec(0x19,words+12);
    }
    exec(0x11,NULL);
    exec(0x1b,words+24);
    ctr_placement_attributes(words);
    exec(0x70,words+30);
    c->placed=st->vec;
    c->scaled=st->pos;
    c->clip=st->clip;
    c->proj=st->proj;
    c->generation=generation;
    c->wide=wide;
    c->result=g_hw.box_result;
    c->bounds=0;
    memcpy(c->words,words,sizeof c->words);
    c->valid=1;
finished:
    /* Same parser tail as the normal four-command header. The second
     * complete header is handled in-place without touching g_hw.ops. */
    g_hw.have=g_hw.need=3;
    g_hw.slot=4;
    g_hw.in_packet=0;
    return 1;
}
