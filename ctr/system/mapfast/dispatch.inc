#ifdef CTR_NATIVE_MAP
/* A busy or nonempty command buffer has ordering obligations. A disabled
 * DMA channel splits even long lists, leaving a different FIFO cursor.
 * Leave all three cases to the SDK. Long transfers are synchronous on
 * this port. Keep the first-use hardware detection performed by SendDL. */
unsigned ctr_map_try_run(const CtrMapShape *draw,unsigned count)
{
    if (gNnsG3dGeState.busy || (gNnsG3dGeState.list && gNnsG3dGeState.list->count) ||
        GXi_DmaId==(u32)-1) return 0;
    (void)OS_IsRunOnTwl();
    return ctr_map_native_run(draw,count);
}
#endif
