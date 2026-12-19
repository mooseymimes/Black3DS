/* A normal buffered GX op looks the same address up twice. The first
 * access arms a deferred write, the second resolves it and resets the
 * port to the sentinel. No caller can observe the intermediate write
 * unless the registry has aliases or write hooks. */
int ctr_map_window(BwIoAccessHook hook, u8 **live, u8 **synced)
{
    if (!g_ready || ctr_io_registered || ctr_ports[0x400/64] != hook)
        return 0;
    if (ctr_writer_groups & ctr_group(0x400)) {
        for (int i=0;i<g_hook_count;++i)
            if (g_hooks[i].off<0x404 && g_hooks[i].off+g_hooks[i].width>0x400)
                return 0;
    }
    *live=g_io_lo+0x400;
    *synced=g_io_synced+0x400;
    return 1;
}
