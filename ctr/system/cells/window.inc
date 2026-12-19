/* Direct access is safe only for the standard GX port owner. An alias
 * or any extra write observer forces ordinary SDK stores. */
#include "system/cadence.h"
int ctr_cell_window(BwIoAccessHook hook, u8 **live, u8 **synced)
{
    if (!g_ready || ctr_io_registered) return 0;
    for (unsigned i=0x440/64;i<=0x504/64;++i)
        if (ctr_ports[i]!=hook) return 0;
    const u32 groups=ctr_group(0x440)|ctr_group(0x480)|ctr_group(0x4c0)|ctr_group(0x500);
    if (!CTR_CADENCE_ACTIVE || (ctr_writer_groups & groups))
        for (int i=0;i<g_hook_count;++i)
            if (g_hooks[i].off<0x508 && g_hooks[i].off+g_hooks[i].width>0x440) return 0;
    *live=g_io_lo+0x400;
    *synced=g_io_synced+0x400;
    return 1;
}

extern BwIoAccessHook ctr_cell_divider(void);
int ctr_cell_ortho_window(BwIoAccessHook gx, u8 **live, u8 **synced)
{
    if (!g_ready || ctr_io_registered || ctr_ports[0x280/64]!=ctr_cell_divider() ||
        ctr_ports[0x400/64]!=gx || ctr_ports[0x440/64]!=gx ||
        (ctr_writer_groups & (ctr_group(0x280)|ctr_group(0x400)|ctr_group(0x440)))) return 0;
    *live=g_io_lo;
    *synced=g_io_synced;
    return 1;
}
