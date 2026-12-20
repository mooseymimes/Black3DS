#include "system/mapfast/options.h"
extern int ctr_map_window(BwIoAccessHook hook, u8 **live, u8 **synced);

#if defined(__3DS__) || defined(CTR_MAP_REG_TEST)
#include "system/stride.h"
/* Always sent just before geometry by the static/mixed shape sender.
 * For a complete material packet we can consume its header and parameters
 * as a single register update. No list conversion, allocation or vertices.
 * The two light operations do not increment gx.commands. Preserve the
 * inherited colour, pending polygon attribute and packed FIFO cursor
 * exactly as the split-header fast path in ctr_fifo_batch leaves them. */
static inline void ctr_map_consumed(u32 header,u32 need,u32 have)
{
    memcpy(g_hw.ops,&header,sizeof header);
    g_hw.slot=4;
    g_hw.need=need;
    g_hw.have=have;
    g_hw.par[0]=0;
}

#ifndef CTR_MESH_REFERENCE
#include "system/mapfast/short.inc"
#endif

static inline void ctr_map_material(const u32 *args)
{
    if (g3d_light_dif_amb(&g_hw.light,args[0])) set_color((u16)(args[0]&0x7fffu));
    g3d_light_spe_emi(&g_hw.light,args[1]);
    g_hw.gx.poly_attr_pending=args[2];
    g_hw.gx.teximage=args[4];
    g_hw.gx.pltt_base=args[5];
}

#ifdef CTR_NATIVE_MAP
#include "system/mapfast/native.inc"
#endif

static inline int ctr_map_registers(u32 cmd,const u32 *args,u32 words)
{
#ifndef CTR_MESH_REFERENCE
    /* The SDK passes small display lists here as a header and a separate
     * argument span. No assumption that args[-1] is readable. */
    if ((cmd==0x24212240u || cmd==0x23212240u) && CTR_CREST_ACTIVE &&
        ctr_short_shape(cmd,args,words)) return 1;
#endif
    if (cmd>=0x10 && cmd<=0x1c && words && words==param_count(cmd)) {
        /* A balanced matrix command still goes through exec, including
         * stack errors, projection state and status publication. */
        ctr_map_consumed(cmd,words,words);
        exec(cmd,args);
        return 1;
    }
    if (cmd==0x00101610u && words==18 && args[0]==G3D_MTX_MODE_TEXTURE) {
        ctr_map_consumed(cmd,1,0);
        memcpy(&g_hw.gx.mtx.tex,args+1,sizeof g_hw.gx.mtx.tex);
        g_hw.gx.mtx.mode=args[17]&3u;
    } else if (cmd==0x00293130u && words==6 && args[3]==0x00002b2au) {
        ctr_map_consumed(cmd,1,0);
        ctr_map_material(args);
    } else return 0;
    g_hw.gx.commands+=3;
    publish_stat();
    publish_ram_count();
    return 1;
}
#endif

int ctr_map_command(unsigned cmd, const void *params, unsigned words)
{
    u8 *live,*synced;
    if (!g_hw.ready || g_hw.in_list || g_tr.on || g_snap_on ||
        cmd==G3D_HW_SENTINEL || !ctr_map_window(access_hook,&live,&synced))
        return 0;
    resolve_pending();
#if defined(__3DS__) || defined(CTR_MAP_REG_TEST)
    if (CTR_STRIDE_ACTIVE && !g_hw.in_packet &&
        g_hw.vtx_adjusted==g_hw.geom.n_verts && params && !((uintptr_t)params&3u)) {
        /* The regular send sees both registers set to the sentinel before
         * reading params. Preserve that order even for aliased input. */
        bw_wr32(synced,G3D_HW_SENTINEL);
        bw_wr32(live,G3D_HW_SENTINEL);
        if (ctr_map_registers(cmd,params,words)) return 1;
    }
#endif
    /* Preserve the live port during command execution as well as the
     * synchronized mirror. The SDK claims the second pending write before
     * sending arguments, even when the command has no arguments. */
    bw_wr32(synced,G3D_HW_SENTINEL);
    bw_wr32(live,cmd);
    store(G3D_HW_GXFIFO,cmd);
    bw_wr32(live,G3D_HW_SENTINEL);
    g3d_hw_fifo_send(params,words*4u);
    return 1;
}
