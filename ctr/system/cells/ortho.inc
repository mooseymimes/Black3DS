/* The orthographic MCSS body always uses one of two projections. Evaluate
 * the SDK's three fixed-point reciprocals and rounding steps at compile
 * time. The shadow still restores the current scene's own projection. */
#include "cp.h"
extern int ctr_cell_ortho_window(BwIoAccessHook, u8 **, u8 **);
typedef struct {
    G3dMtx matrix;
    u64 numerator,denominator;
    s64 quotient,remainder;
} CtrCellOrtho;

#define CELL_NUM ((s64)4096 << 32)
#define CELL_MUL(a,d) (((a)*(CELL_NUM/(d)) + 0x80000000LL) >> 32)
#define CELL_ORTHO(f) { {{CELL_MUL(8192,16<<16),0,0,0, \
    0,CELL_MUL(8192,12<<16),0,0, 0,0,CELL_MUL(8192,4096-(f)),0, \
    0,0,CELL_MUL(4096+(f),4096-(f)),4096}}, \
    CELL_NUM,(u32)(4096-(f)),CELL_NUM/(4096-(f)),CELL_NUM%(4096-(f)) }
static const CtrCellOrtho ctr_cell_projections[2]={
    CELL_ORTHO(1024<<12), CELL_ORTHO(512<<12)
};
#undef CELL_ORTHO
#undef CELL_MUL
#undef CELL_NUM

#include "system/cells/camera.inc"

int ctr_cell_ortho(unsigned near_range)
{
    u8 *live,*synced;
    if (!CTR_CREST_ACTIVE || !CTR_CELL_ACTIVE || !g_hw.ready || g_hw.in_list ||
        g_tr.on || g_snap_on || g_hw.in_packet || g_hw.d_have ||
        g_hw.vtx_adjusted!=g_hw.geom.n_verts ||
        !ctr_cell_ortho_window(access_hook,&live,&synced)) return 0;
    /* Only drain the previous cell's END or RESTORE, or the sprite's
     * texture binding. Leave unrelated pending commands on the SDK path. */
    if (g_hw.pending && g_hw.pending!=G3D_HW_GXFIFO+4*0x41 &&
        g_hw.pending!=G3D_HW_GXFIFO+4*0x14 &&
        g_hw.pending!=G3D_HW_GXFIFO+4*0x2a) return 0;
    const CtrCellOrtho *p=&ctr_cell_projections[near_range!=0];
    /* The SDK stores both inputs through raw pointers. The divider
     * publishes the final result, remainder and control to both copies. */
    const u16 mode=1;
#define CELL_CP(base,reg,value) memcpy((base)+(BW_REG_##reg-BW_DS_IO_BASE), &(value), sizeof(value))
    CELL_CP(live,DIV_NUMER,p->numerator);
    CELL_CP(live,DIV_DENOM,p->denominator);
    CELL_CP(live,DIVCNT,mode);
    CELL_CP(synced,DIVCNT,mode);
    CELL_CP(live,DIV_RESULT,p->quotient);
    CELL_CP(synced,DIV_RESULT,p->quotient);
    CELL_CP(live,DIV_REM,p->remainder);
    CELL_CP(synced,DIV_REM,p->remainder);
#undef CELL_CP
    if (CTR_TEMPO_ACTIVE && g_hw.pending==G3D_HW_GXFIFO+4*0x41 &&
        g_hw.gx.out==&g_hw.geom && bw_io_read32(g_hw.pending)==0) {
        /* The shadow quad closes before the projection changes. Its
         * zero parameter and status are also the projection's end state. */
        g_hw.pending=0;
        ctr_cell_close(&g_hw.gx);
    } else resolve_pending();
    /* MODE 0, then a standalone MTX_LOAD_4x4 FIFO packet. The batched
     * decoder consumes the matrix in place, leaving only par[0] cleared.
     * MODE 2 remains a pending port store until the next GX operation. */
    g_hw.gx.mtx.mode=G3D_MTX_MODE_PROJECTION;
    g_hw.gx.mtx.proj=p->matrix;
    g_hw.gx.mtx.clip_dirty=1;
    g_hw.gx.commands+=2;
    g_hw.d_op=0x10;
    g_hw.d_par[0]=0;
    g_hw.ops[0]=0x16;
    g_hw.ops[1]=g_hw.ops[2]=g_hw.ops[3]=0;
    g_hw.par[0]=0;
    g_hw.slot=4;
    g_hw.have=g_hw.need=16;
    bw_wr32(live+0x400,0x16);
    bw_wr32(synced+0x400,G3D_HW_SENTINEL);
    bw_wr32(live+0x440,2);
    bw_wr32(synced+0x440,G3D_HW_SENTINEL);
    g_hw.pending=G3D_HW_PORTS;
    publish_stat();
    publish_ram_count();
    return 1;
}
