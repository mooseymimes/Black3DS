/* Hide the Pokemon, its marks and its item while the editor covers them.
 * Appended to p_sta_sub.c. The visible state is put back exactly. */
void ctr_sum_sub_hide(PStaSubWork *work, unsigned *saved)
{
    int i;
    *saved=0;
    for (i=0;i<STA_SUB_ICON_COUNT;i++) {
        if (CLACT_GetActorDrawEnable(work->iconObj[i])) *saved|=1u<<i;
        CLACT_SetActorDrawEnable(work->iconObj[i],0);
    }
    for (i=0;i<2;i++) {
        if (!work->mcss[i]) continue;
        if (!MCSS_GetVanishFlag(work->mcss[i])) *saved|=256u<<i;
        MCSS_SetVanishFlag(work->mcss[i]);
    }
    work->isTouching=0;
}

void ctr_sum_sub_show(PStaSubWork *work, unsigned saved)
{
    int i;
    for (i=0;i<STA_SUB_ICON_COUNT;i++)
        CLACT_SetActorDrawEnable(work->iconObj[i],(saved>>i)&1);
    for (i=0;i<2;i++)
        if (work->mcss[i] && (saved&(256u<<i))) MCSS_ResetVanishFlag(work->mcss[i]);
    BMP_WIN_MakeScreen(work->itemWin);
    BG_SYS_MarkTileDirty(1);
}
