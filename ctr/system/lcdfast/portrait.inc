#include "system/lcdfast/trainer.inc"

/* Decode the Xtransceiver and Trainer Card's identity-mapped 256x256
 * backgrounds one tile at a time. Keep the engine's tile flips, avatar
 * overrides and transparent index. No data survives a draw. */
static int ctr_portrait_tiles(const Engine *e, u32 n, u16 cnt, const u8 *ext,
                              u8 *px, RasMemo *mm)
{
    G2dAffine m;
    s32 rx, ry;
    if ((cnt >> 14) != 1u || (!ext && !ctr_trainer_layout(e,n,cnt))) return 0;
    /* The affine sampler can borrow the identity path's palette space. */
    u32 colors[16*256], ready = 0;
    read_affine(e, n, &m, &rx, &ry);
    if (m.pa != 256 || m.pd != 256 || m.pb || m.pc || rx || ry)
        return !ext && ctr_trainer_affine(e,n,cnt,px,mm,m,rx,ry,colors);

    const u8 *map = e->bgv + screen_base(e, cnt);
    for (u32 y = 0; y < SCREEN_H; y += 8) {
        for (u32 x = 0; x < SCREEN_W; x += 8) {
            u32 entry = bw_rd16(map);
            map += 2;
            u32 bank = ext ? G2D_SCR_PAL(entry) : 0;
            const u8 *pal = ext ? ext + bank * 512 : e->bg_pal_raw;
            u32 *lut = colors + bank*256;
            if (!(ready & (1u << bank))) {
                ready |= 1u << bank;
                lut[0] = 0;
                for (u32 v = 1; v < 256; ++v)
                    put_rgb((u8 *)(lut + v), bgr555(bw_rd16(pal + v * 2)));
            }
            if (mm->entry != entry) {
                g2d_bg_tile(&e->ncgr[n], G2D_SCR_TILE(entry), G2D_SCR_HFLIP(entry),
                            G2D_SCR_VFLIP(entry), mm->tile);
                mm->entry = entry;
                player_tile(pal, mm);
            }
            for (u32 j = 0; j < 8; ++j) {
                u8 *line = px + ((y + j) * SCREEN_W + x) * 4;
                const u8 *row = mm->tile + j * 8;
                if (!mm->rgb_ok) {
                    for (u32 i = 0; i < 8; ++i)
                        memcpy(line + i * 4, lut + row[i], 4);
                } else {
                    for (u32 i = 0; i < 8; ++i) {
                        if (!row[i]) continue;
                        memcpy(line + i * 4, mm->rgb + (j * 8 + i) * 3, 3);
                        line[i * 4 + 3] = 255;
                    }
                }
            }
        }
    }
    return 1;
}
