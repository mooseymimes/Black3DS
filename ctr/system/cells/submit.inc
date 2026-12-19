/* Each cell used to translate every port address, run the GX hook and
 * publish status after every command. No register read occurs inside
 * these packets. Execute all original GX commands and publish once. */
#include "system/cells/packet.h"
extern int ctr_cell_window(BwIoAccessHook, u8 **, u8 **);
#include "system/cells/quad.inc"
#include "system/cells/setup.inc"
#include "system/cells/ortho.inc"
int ctr_cell_submit(const unsigned *words,unsigned count)
{
    u8 *ports,*synced;
    if (!g_hw.ready || g_hw.in_list || g_tr.on || g_snap_on ||
        count<2 || count>144 || !ctr_cell_window(access_hook,&ports,&synced)) return 0;
    /* A sentinel port value is ignored by the normal deferred store
     * protocol. Let that path handle it, including partial commands. */
    for (unsigned i=0;i<count;++i)
        if (words[i]==G3D_HW_SENTINEL) return 0;
    resolve_pending();
    if (g_hw.d_have) return 0;
    g_hw.in_list=1;
    const unsigned *end=words+count;
    while (words<end) {
        const unsigned cmd=*words++, op=cmd&255, n=cmd>>8;
        /* The access hook leaves the synchronized mirror at the sentinel,
         * with the last value in the live register. As on a raw store, the
         * very last write (END or MTX_RESTORE) is still pending on return. */
        bw_wr32(synced+op*4,G3D_HW_SENTINEL);
        bw_wr32(ports+op*4,words[n-1]);
        if (words+n==end) {
            g_hw.pending=G3D_HW_GXFIFO+op*4;
            break;
        }
        if (op!=0x41) g_hw.d_op=op;
        for (unsigned k=0;k<n;++k) g_hw.d_par[k]=words[k];
        exec(op,g_hw.d_par);
        words+=n;
    }
    g_hw.in_list=0;
    publish_stat();
    publish_ram_count();
    return 1;
}
