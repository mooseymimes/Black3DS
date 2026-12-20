/* The lower Trainer Card screen uses extended affine tiles with the
 * ordinary 256-colour palette. Neither map wraps. WIN0 can appear during
 * the transition and is applied later by the compositor. */
static int ctr_trainer_layout(const Engine *e,u32 n,u16 cnt)
{
#ifdef CTR_LCD_REFERENCE
    return 0;
#else
    return !e->main && e->scale==1 && e->bg_pal_raw && !g_shift_x && !g_shift_y &&
           (e->dispcnt&~0x2000u)==0x00011f15u && reg32(e,8)==0x0d070c00u &&
           reg32(e,12)==0x4f114e0au && ((n==2 && cnt==0x4e0a) || (n==3 && cnt==0x4f11));
#endif
}

/* Advance the signed 8.8 sampling position once per pixel. The 28-bit
 * origin plus two signed 16-bit steps over the LCD fits in s32. Casting
 * before the shift puts negative positions outside either 256-pixel map.
 * The caller allocated transparent pixels for the clipped parts. */
static int ctr_trainer_affine(const Engine *e,u32 n,u16 cnt,u8 *px,RasMemo *mm,
                              G2dAffine m,s32 rx,s32 ry)
{
    const u8 *map=e->bgv+screen_base(e,cnt);
    u32 colors[256];
    colors[0]=0;
    for (unsigned i=1;i<256;++i) put_rgb((u8 *)(colors+i),e->bg_colors[i]);
    for (unsigned y=0;y<SCREEN_H;++y,rx+=m.pb,ry+=m.pd) {
        s32 sx=rx,sy=ry;
        for (unsigned x=0;x<SCREEN_W;++x,sx+=m.pa,sy+=m.pc,px+=4) {
            unsigned u=(u32)sx>>8,v=(u32)sy>>8;
            if ((u|v)>=256) continue;
            unsigned entry=bw_rd16(map+64*(v>>3)+2*(u>>3));
            if (mm->entry!=entry) {
                g2d_bg_tile(&e->ncgr[n],G2D_SCR_TILE(entry),G2D_SCR_HFLIP(entry),
                            G2D_SCR_VFLIP(entry),mm->tile);
                mm->entry=entry;
                player_tile(e->bg_pal_raw,mm);
            }
            unsigned at=(v&7)*8+(u&7),index=mm->tile[at];
            if (!mm->rgb_ok) memcpy(px,colors+index,4);
            else if (index) {
                memcpy(px,mm->rgb+3*at,3);
                px[3]=255;
            }
        }
    }
    return 1;
}
