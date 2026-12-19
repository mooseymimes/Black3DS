/* Direct equivalent of the two MCSS slot restores, transforms and quads.
 * Never merge successive fixed-point operations. Rotations and translations
 * truncate once per dot product and every scale truncates separately. */
#ifdef __3DS__
#include "telemetry.h"
#endif

static inline fx32 ctr_cell_mul(fx32 a,fx32 b)
{
    return (fx32)(((s64)a*b)>>12);
}

static inline void ctr_cell_matrix(fx32 *out,const fx32 *m,const CtrCellDraw *p,
                                   int flip,fx32 depth,int vector)
{
    const fx32 sx=flip ? -p->sx : p->sx, dx=flip ? -p->x : p->x;
    for (unsigned i=0;i<4;++i) {
        fx32 x=m[i],y=m[4+i];
        fx32 t=m[12+i]+(fx32)(((s64)p->tx*x+(s64)p->ty*y+(s64)depth*m[8+i])>>12);
        if (p->sin || p->cos!=4096) {
            const fx32 r=(fx32)(((s64)p->cos*x+(s64)p->sin*y)>>12);
            y=(fx32)(((s64)p->cos*y-(s64)p->sin*x)>>12);
            x=r;
        }
        /* In POSVEC mode translations affect both matrices but scales
         * affect only position. Row 2 never changes under this sequence. */
        if (!vector) {
            x=ctr_cell_mul(x,sx);
            y=ctr_cell_mul(y,p->sy);
        }
        t+=(fx32)(((s64)x*dx+(s64)y*p->y)>>12);
        if (!vector) {
            x=ctr_cell_mul(x,p->width);
            y=ctr_cell_mul(y,p->height);
        }
        if (flip) t+=(fx32)(-(s64)x>>4);
        out[i]=x;
        out[i+4]=y;
        out[i+8]=m[i+8];
        out[i+12]=t;
    }
}

#include "system/cells/reuse.inc"

static void ctr_cell_quad(G3dGx *gx,const CtrCellDraw *p,int shadow)
{
    G3dMtxStack *st=&gx->mtx;
    G3dGeom *g=gx->out;
    fx32 fresh[4][4];
    const fx32 (*clip)[4]=ctr_cell_corners(gx,p,shadow,fresh);
    const int perspective=(st->proj.m[3]|st->proj.m[7]|st->proj.m[11])!=0;
    gx->poly_attr=gx->poly_attr_pending=shadow ? p->shadow_attr : p->attr;
    gx->pltt_base=shadow ? p->shadow_palette : p->palette;
    gx->begin_mode=G3D_PRIM_QUADS;
    gx->batch_first=g->n_verts;
    gx->batch_count=4;
    gx->batch_open=1;
    gx->vtx_cmd_count[0]+=4;
    G3dVertex *v=g->verts+g->n_verts;
    for (unsigned i=0;i<4;++i) {
        v[i]=(G3dVertex){i>=2 ? 256 : 0, i==1 || i==2 ? -256 : 0, 0,
            clip[i][0],clip[i][1],clip[i][2],clip[i][3],
            (s16)p->uv[i],(s16)(p->uv[i]>>16),gx->cr,gx->cg,gx->cb,perspective};
    }
    g->n_verts+=4;
    gx->cs=v[3].s; gx->ct=v[3].t;
    gx->cx=256; gx->cy=gx->cz=0;
}

static int ctr_cell_safe_words(const CtrCellDraw *p)
{
    /* Any sentinel data word must use the ordinary direct-port protocol. */
    const u32 bad=G3D_HW_SENTINEL;
    if ((u32)p->tx==bad || (u32)p->ty==bad || p->depth==bad ||
        (u32)p->width==bad || (u32)p->height==bad || (u32)p->sy==bad ||
        (u32)p->y==bad || p->palette==bad || p->attr==bad ||
        p->uv[0]==bad || p->uv[1]==bad || p->uv[2]==bad || p->uv[3]==bad) return 0;
    if ((!p->flip || p->shadow) && ((u32)p->x==bad || (u32)p->sx==bad)) return 0;
    if (p->flip && (0u-p->x==bad || 0u-p->sx==bad)) return 0;
    if (p->shadow && (p->shadow_attr==bad || p->shadow_palette==bad)) return 0;
    /* Both trig values come from the signed 16-bit sine table. */
    return 1;
}

/* The body has exactly four independent corners. The shadow's pending
 * END can sometimes use this same close on the next orthographic setup.
 * Keep the normal GX assembler for any growth or incomplete batch. */
static inline void ctr_cell_close(G3dGx *gx)
{
    G3dGeom *g=gx->out;
    if (!CTR_TEMPO_ACTIVE || !g || !gx->batch_open || gx->batch_count!=4 ||
        gx->begin_mode!=G3D_PRIM_QUADS || g->n_polys>=g->cap_polys ||
        g->cap_idx-g->n_idx<4) {
        g3d_gx_exec(gx,0x41,NULL);
        return;
    }
    g->polys[g->n_polys++]=(G3dPoly){g->n_idx,4,gx->poly_attr,gx->teximage,gx->pltt_base};
    const u32 b=gx->batch_first;
    u32 *idx=g->idx+g->n_idx;
    idx[0]=b; idx[1]=b+1; idx[2]=b+2; idx[3]=b+3;
    g->n_idx+=4;
    gx->batch_count=gx->batch_open=0;
    ++gx->commands;
}

int ctr_cell_draw(const CtrCellDraw *p)
{
    u8 *live,*synced;
    if (!CTR_CELL_ACTIVE) return 0;
#ifdef __3DS__
    if (ctr_collect) ++ctr_cell_tests;
#endif
    if (!g_hw.ready || g_hw.in_list || g_tr.on || g_snap_on ||
        !ctr_cell_window(access_hook,&live,&synced) || !ctr_cell_safe_words(p)) return 0;
    G3dGx *gx=&g_hw.gx;
    G3dGeom *g=&g_hw.geom;
    /* The projection helper leaves POSVEC pending. A full cell overwrites
     * d_op and d_par and publishes status itself. Preserve the ordinary
     * pending resolution if a later capacity or texture check declines. */
    int mode=CTR_TEMPO_ACTIVE && g_hw.pending==G3D_HW_PORTS && !g_hw.d_have &&
        !g_hw.in_packet && bw_rd32(live+4*0x10)==G3D_MTX_MODE_POSVEC;
    if (!mode) resolve_pending();
    unsigned n=p->shadow ? 8 : 4;
    if (g_hw.d_have || gx->batch_open || gx->out!=g || g_hw.viewport!=FULL_VIEWPORT ||
        g_hw.vtx_adjusted!=g->n_verts || (!mode && gx->mtx.mode!=G3D_MTX_MODE_POSVEC) ||
        g->cap_verts-g->n_verts<n || (p->shadow &&
        (g->cap_idx-g->n_idx<4 || g->cap_polys==g->n_polys))) goto fallback;
    if ((gx->teximage>>30)==1) {
        const fx32 *t=gx->mtx.tex.m;
        if ((t[0]^4096)|t[1]|t[4]|(t[5]^4096)|t[8]|t[9]|t[12]|t[13]) goto fallback;
    }
    if (mode) {
        g_hw.pending=0;
        gx->mtx.mode=G3D_MTX_MODE_POSVEC;
        ++gx->commands;
    }
#ifdef __3DS__
    if (ctr_collect) ++ctr_cell_hits;
#endif
    ctr_cell_quad(gx,p,0);
    ctr_cell_close(gx);
    gx->mtx.proj=gx->mtx.proj_save;
    gx->mtx.clip_dirty=1;
    if (p->shadow) ctr_cell_quad(gx,p,1);
    gx->commands+=20+p->flip+17*p->shadow; /* body END counted above */
    g_hw.vtx_adjusted=g->n_verts;
    /* Only final register values are observable. The unused high words
     * in the direct decoder are left over from the rotation. */
    g_hw.d_par[0]=p->shadow ? 256 : 2;
    g_hw.d_par[1]=0;
    g_hw.d_par[2]=p->flip && !p->shadow ? 0 : 4096;
    g_hw.d_par[3]=0u-p->sin; g_hw.d_par[4]=p->cos;
    g_hw.d_par[5]=g_hw.d_par[6]=g_hw.d_par[7]=0;
    g_hw.d_par[8]=4096;
    g_hw.d_op=p->shadow ? 0x23 : 0x10;
#define CTR_CELL_PORT(op,v) do { bw_wr32(synced+4*(op),G3D_HW_SENTINEL); \
                                 bw_wr32(live+4*(op),(v)); } while (0)
    CTR_CELL_PORT(0x10,2);
    CTR_CELL_PORT(0x14,30);
    CTR_CELL_PORT(0x1a,4096);
    CTR_CELL_PORT(0x1b,4096);
    CTR_CELL_PORT(0x1c,0);
    CTR_CELL_PORT(0x22,p->uv[3]);
    CTR_CELL_PORT(0x23,0);
    CTR_CELL_PORT(0x29,gx->poly_attr);
    CTR_CELL_PORT(0x2b,gx->pltt_base);
    CTR_CELL_PORT(0x40,1);
    CTR_CELL_PORT(0x41,0);
#undef CTR_CELL_PORT
    g_hw.pending=G3D_HW_GXFIFO+4*(p->shadow ? 0x41 : 0x14);
    publish_stat();
    publish_ram_count();
    return 1;
fallback:
    if (mode) resolve_pending();
    return 0;
}
