/* Submit a consecutive run of static MAT/SHP pairs from the map directly
 * to the lit mesh and PICA instance recorder. The first ordinary send
 * populates the mesh cache. Never hold an entry over a miss, a callback
 * or an allocation which could recycle that cache. The streamer's memory
 * can be reused between draws, so compare all source words even on hits. */
unsigned ctr_map_native_run(const CtrMapShape *draw,unsigned count)
{
    G3dGx *gx=&g_hw.gx;
    G3dGeom *g=&g_hw.geom;
    u8 *live,*synced;
    if (!CTR_NATIVE_MAP_ACTIVE || !g_hw.ready || g_hw.in_packet || g_hw.in_list ||
        g_hw.pending || g_tr.on || g_snap_on || gx->batch_open || gx->out!=g ||
        g_hw.viewport!=FULL_VIEWPORT || g_hw.vtx_adjusted!=g->n_verts ||
        !ctr_map_window(access_hook,&live,&synced)) return 0;

    unsigned used=0,bytes=0;
    for (;used<count;++used) {
        const CtrMapShape *d=draw+used;
        const u32 *a=d->args;
        const G3dPoly material={0,3,a[2],a[4],a[5]};
        const u32 mask=G3D_ATTR_LIGHTS(a[2]);
        if (!mask || G3D_ATTR_ALPHA(a[2])!=31 || G3D_ATTR_MODE(a[2])==3 ||
            ctr_translucent(&material) || d->bytes<256 || d->bytes>12288*4 ||
            !d->list || (((uintptr_t)d->list | d->bytes)&3u)) break;
        const u32 n=d->bytes/4;
        CtrMesh *m=ctr_mesh_cached(d->list,n,ctr_mesh_bucket(d->list,n));
        if (!m || !m->lighting || m->slots || m->scaled || !m->polygons ||
            m->count>g->cap_verts-g->n_verts) break;

        /* No command in an accepted mesh can observe the FIFO port,
         * GXSTAT or RAM_COUNT. Publish once, before returning to the SDK.
         * DIF_AMB and SPE_EMI don't contribute to the GX command count. */
        ctr_map_material(a);
        const u32 commands=gx->commands+3;
        ctr_lit_submit(gx,m,mask);
        ctr_mesh_finish(gx,m,commands);
        bytes+=d->bytes;
    }
    if (used) {
        bw_wr32(synced,G3D_HW_SENTINEL);
        bw_wr32(live,G3D_HW_SENTINEL);
        ctr_map_consumed(0x293130,1,0);
        publish_stat();
        publish_ram_count();
        if (ctr_collect) {
            ctr_native_shapes+=used;
            ctr_native_bytes+=bytes;
        }
    }
    return used;
}
