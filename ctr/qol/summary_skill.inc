/* Top-screen stats for the summary editor, using the stats page's own
 * windows and printer. Appended to p_sta_skill.c. */
void ctr_sum_top_setup(PStatusWork *wk, PStaSkillWork *work)
{
    int i;
    for (i=0;i<=STA_SKILL_WIN_ABILITY;i++) {
        const u8 *t=P_STA_SKILL_WindowTemplates+i*4;
        work->win[i]=BMP_WIN_Create(4,t[0],t[1],t[2],t[3],14,1);
    }
    BMP_WIN_SetPalette(work->win[STA_SKILL_WIN_HP_BAR],13);
    P_STA_SKILL_PrintStatsPage(wk,work);
}

void ctr_sum_top_free(PStaSkillWork *work)
{
    int i;
    for (i=0;i<=STA_SKILL_WIN_ABILITY;i++) BMP_WIN_Delete(work->win[i]);
}

void ctr_sum_top_show(PStatusWork *wk, PStaSkillWork *work)
{
    P_STA_SKILL_ApplyStatsScreen(wk,work);
}

void ctr_sum_top_hide(PStaSkillWork *work)
{
    BG_SYS_ClearLayerEx(4,0);
    BG_SYS_MarkTileDirty(4);
    CLACT_SetActorDrawEnable(work->statsObj,0);
}

/* The ability text comes from the card, so it is only read when it changes. */
void ctr_sum_top_print(PStatusWork *wk, PStaSkillWork *work, int ability)
{
    int i;
    for (i=0;i<=STA_SKILL_WIN_ABILITY;i++)
        if (i!=STA_SKILL_WIN_ABILITY || ability) BMP_Clear(BMP_WIN_GetBmp(work->win[i]),0);
    ctr_sum_skip_ability=!ability;
    P_STA_SKILL_PrintStatsPage(wk,work);
    ctr_sum_skip_ability=0;
}

/* Returns 1 once the queued text has reached the screen. */
int ctr_sum_top_flush(PStatusWork *wk, PStaSkillWork *work)
{
    int i;
    if (PRINTSYS_QUE_IsFinished(wk->printQue)!=1) return 0;
    for (i=0;i<=STA_SKILL_WIN_ABILITY;i++) {
        BMP_WIN_TransferChars(work->win[i]);
        BMP_WIN_MakeScreen(work->win[i]);
    }
    BG_SYS_MarkTileDirty(4);
    return 1;
}
