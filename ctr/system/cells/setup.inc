/* Matrix setup for one MCSS actor, before the individual cell draws.
 * POSVEC starts with the same camera in both matrices. Compute the common
 * rotations once, preserving the truncation at each GX command, then scale
 * only the position matrix. Leave the final MTX_STORE pending as usual. */
static inline void ctr_pose_rotate(fx32 *x,fx32 *y,fx32 s,fx32 c)
{
    if (s==0 && c==4096) return;
    const fx32 a=*x,b=*y;
    *x=(fx32)(((s64)c*a+(s64)s*b)>>12);
    *y=(fx32)(((s64)c*b-(s64)s*a)>>12);
}

int ctr_pose_setup(const CtrPoseSetup *p,int shadow)
{
    u8 *live,*sync;
    if (!CTR_CADENCE_ACTIVE || !CTR_CELL_ACTIVE || !g_hw.ready || g_hw.in_list ||
        g_tr.on || g_snap_on || g_hw.in_packet ||
        !ctr_cell_window(access_hook,&live,&sync)) return 0;
    /* Trig values are from the signed halfword table. A sentinel in any
     * other direct store is a skipped word, handled by the normal path. */
    const u32 bad=G3D_HW_SENTINEL;
    if ((u32)p->tx==bad || (u32)p->ty==bad || (u32)p->sx==bad || (u32)p->sy==bad ||
        (shadow && ((u32)p->x==bad || (u32)p->y==bad || (u32)p->z==bad))) return 0;
    if (g_hw.pending && g_hw.pending!=G3D_HW_GXFIFO+4*0x1c) return 0;
    resolve_pending();
    G3dMtxStack *st=&g_hw.gx.mtx;
    if (g_hw.d_have || g_hw.vtx_adjusted!=g_hw.geom.n_verts ||
        st->mode!=G3D_MTX_MODE_POSVEC || memcmp(st->pos.m,st->vec.m,sizeof st->pos.m)) return 0;
    fx32 *v=st->vec.m,*m=st->pos.m;
    for (unsigned i=0;i<4;++i) {
        fx32 x=v[i],y=v[i+4],z=v[i+8],t=v[i+12];
        if (shadow) {
            t+=(fx32)(((s64)p->x*x+(s64)p->y*y+(s64)p->z*z)>>12);
            ctr_pose_rotate(&y,&z,p->rx_s,p->rx_c);
        }
        t+=(fx32)(((s64)p->tx*x+(s64)p->ty*y)>>12);
        if (shadow) ctr_pose_rotate(&x,&y,p->rz_s,p->rz_c);
        ctr_pose_rotate(&x,&y,p->s,p->c);
        v[i]=x;
        v[i+4]=y;
        m[i]=ctr_cell_mul(x,p->sx);
        m[i+4]=ctr_cell_mul(y,p->sy);
        m[i+8]=v[i+8]=z;
        m[i+12]=v[i+12]=t;
    }
    st->clip_dirty=1;
    g_hw.gx.commands+=shadow ? 6 : 3;
    g_hw.d_op=0x1b;
    g_hw.d_par[0]=p->sx; g_hw.d_par[1]=p->sy; g_hw.d_par[2]=4096;
    g_hw.d_par[3]=0u-p->s; g_hw.d_par[4]=p->c;
    g_hw.d_par[5]=g_hw.d_par[6]=g_hw.d_par[7]=0;
    g_hw.d_par[8]=4096;
    bw_wr32(live+4*0x1c,0);
    bw_wr32(live+4*0x1a,4096);
    bw_wr32(live+4*0x1b,4096);
    bw_wr32(live+4*0x13,shadow ? 30 : 29);
    bw_wr32(sync+4*0x1c,G3D_HW_SENTINEL);
    bw_wr32(sync+4*0x1a,G3D_HW_SENTINEL);
    bw_wr32(sync+4*0x1b,G3D_HW_SENTINEL);
    bw_wr32(sync+4*0x13,G3D_HW_SENTINEL);
    g_hw.pending=G3D_HW_GXFIFO+4*0x13;
    publish_stat();
    publish_ram_count();
    return 1;
}
