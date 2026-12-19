#pragma once

/* MASTER_BRIGHT acts on the six-bit stage. Unchanged 5-bit pixels take
 * the direct expansion instead, as in Eidos' lcdc_display. */
static unsigned ctr_lcd_brightness(u16 reg)
{
    const unsigned mode = reg >> 14, amount = reg & 31;
    return (mode == 1 || mode == 2) && amount
        ? (mode << 14) | (amount < 16 ? amount : 16) : 0;
}

static u8 ctr_lcd_channel(unsigned channel, unsigned mb)
{
    if (!mb) return bgr555((u16)channel).r;
    u8 six[3] = {(u8)g2d_c5to6(channel), 0, 0};
    g2d_master_bright6(six, mb & 31, (mb >> 14) == 1);
    return g2d_c6to8(six[0]);
}

static void ctr_lcd_fill(u8 *rgba, u8 shade)
{
    if (shade == 255) {
        memset(rgba, 255, SCREEN_PX * 4);
        return;
    }
    const u32 color = 0xff000000u | shade * 0x010101u;
    for (unsigned i = 0; i < SCREEN_PX; ++i)
        memcpy(rgba + 4*i, &color, 4);
}

/* A 4 KiB RG table and 256 B BA table fit comfortably in the ARM11
 * data cache. The BA table ignores the bank's high coverage bit. Load
 * a pixel pair per iteration without assuming aligned input or output.
 * The DS and ARM11 both use little-endian words. */
static void ctr_lcd_bank(const u8 *bank, u16 reg, u8 *rgba)
{
    unsigned mb = ctr_lcd_brightness(reg);
    if (!bank || (mb & 31) == 16) {
        ctr_lcd_fill(rgba, ctr_lcd_channel(0, mb));
        return;
    }
    /* Only the display thread uses these conversion tables. */
    static u32 rg[1024], ba[64];
    u8 channel[32];
    for (unsigned i = 0; i < 32; ++i) {
        channel[i] = ctr_lcd_channel(i, mb);
        ba[i] = ba[i+32] = 0xff000000u | ((u32)channel[i] << 16);
    }
    for (unsigned g = 0; g < 32; ++g)
        for (unsigned r = 0; r < 32; ++r)
            rg[32*g+r] = channel[r] | ((u32)channel[g] << 8);
    for (unsigned i = 0; i < SCREEN_PX; i += 2) {
        u32 pair;
        memcpy(&pair, bank + 2*i, 4);
        u32 a = rg[pair & 1023] | ba[(pair >> 10) & 63];
        u32 b = rg[(pair >> 16) & 1023] | ba[pair >> 26];
        memcpy(rgba + 4*i, &a, 4);
        memcpy(rgba + 4*i + 4, &b, 4);
    }
}
