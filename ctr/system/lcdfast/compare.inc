#if defined(CTR_LCD_REFERENCE) || defined(CTR_FIFO_REFERENCE) || defined(BLACK3DS_GX_DEBUG)
#define CTR_PANEL_ACTIVE 0
#elif defined(CTR_BENCHMARK) && CTR_BENCHMARK && !defined(CTR_RELAY_COMPARE)
extern int ctr_bench_reference;
#define CTR_PANEL_ACTIVE (!ctr_bench_reference)
#else
#define CTR_PANEL_ACTIVE 1
#endif

/* The field menu uses BG pages 0..1, Save uses 0..2. Both pulse the
 * highlight by changing palette entries. Track every eight-row band
 * containing an index, including the second source of a blend. */
enum { CTR_FIELD_MENU=0x03, CTR_SAVE_PANEL=0x07 };
static u32 ctr_highlight_bands[256];

static int ctr_highlight_panel(unsigned layout)
{
    return layout==CTR_FIELD_MENU || layout==CTR_SAVE_PANEL;
}

#include "system/summit.h"
#include "system/lcdfast/spans.inc"
#include "system/lcdfast/objects.inc"

/* The panel layouts select 1D tiled sprites, 32-byte units. Even the
 * largest 8bpp image ends before byte 1023*32+4096. Bitmap objects use
 * other addressing, so keep the full page comparison if one is enabled. */
static unsigned ctr_panel_pages(const u8 *oam)
{
    for (unsigned i=0;i<128;++i) {
        unsigned a=bw_rd16(oam+8*i);
        if ((a&0x300)!=0x200 && (a&0xc00)==0xc00) return 8;
    }
    return 3;
}

/* Known menus may compare only the map and character pages they use.
 * All other layouts retain the full mapped background comparison. */
static int ctr_sub_same(CtrSubImage *s, const G2dHwState *hw, u32 menu, int *reuse_bg,
                        int *reuse_pixels, unsigned *bands)
{
    const u8 *regs = hw->io + REG_SUB_BASE;
    const u32 dc = bw_rd32(regs);
    u32 mapped = 0;
    int dirty = ctr_changes(s->regs, regs, REG_MASTER_BRIGHT);
    dirty |= ctr_changes(s->regs + REG_MASTER_BRIGHT + 2,
                         regs + REG_MASTER_BRIGHT + 2,
                         sizeof(s->regs) - REG_MASTER_BRIGHT - 2);
    unsigned palette=0;
    const u8 *pal=hw->pal+1024;
    if (memcmp(s->pal,pal,sizeof s->pal)) {
        if (CTR_CADENCE_ACTIVE && *reuse_pixels &&
            (ctr_highlight_panel(menu) || !memcmp(s->pal,pal,512))) {
            if (ctr_highlight_panel(menu)) {
                for (unsigned i=0;i<256;++i)
                    if (bw_rd16(s->pal+2*i)!=bw_rd16(pal+2*i)) *bands|=ctr_highlight_bands[i];
            }
            for (unsigned p=0;p<16;++p)
                if (memcmp(s->pal+512+32*p,pal+512+32*p,32)) palette|=1u<<p;
        } else *reuse_pixels=0;
        memcpy(s->pal,pal,sizeof s->pal);
        dirty=1;
    }
    if (dc & 0xf00u) {
        if (CTR_SUMMIT_ACTIVE && *reuse_bg && ctr_bg_unchanged(s,hw,menu)) {
            mapped=menu;
        } else {
            ctr_ranges.valid=0;
            for (u32 i = 0; i < 8; ++i) {
                if (menu && !(menu & (1u<<i))) continue;
                const u8 *p = ctr_panel_bg_page(hw,menu,i);
                if (!p) continue;
                mapped |= 1u << i;
                int changed = ctr_changes(s->pages[i], p, sizeof(s->pages[i]));
                dirty |= changed;
                if (changed) *reuse_bg = 0;
            }
        }
    }
    if ((mapped & menu) != menu) *reuse_bg = 0;
    if (dc & 0x1000u) {
        if (ctr_changes(s->oam, hw->oam + 1024, sizeof(s->oam))) {
            ctr_obj_plan.valid=0;
            dirty=1;
        }
        if (!CTR_CADENCE_ACTIVE || !*reuse_bg || !*reuse_pixels ||
            !ctr_obj_compare(s,hw,&mapped,bands,palette,&dirty)) {
            if (palette) *reuse_pixels=0;
            const unsigned pages=menu && CTR_PANEL_ACTIVE ? ctr_panel_pages(s->oam) : 8;
            for (u32 i = 0; i < pages; ++i) {
                const u8 *p = hw->obj_page[1][i];
                if (!p) continue;
                mapped |= 1u << (8+i);
                int changed = ctr_changes(s->pages[8+i], p, sizeof(s->pages[8+i]));
                if (changed) *reuse_pixels = 0;
                dirty |= changed;
            }
        }
    }
    for (u32 i = 0; i < 5; ++i) {
        const u8 *p = i < 4 ? hw->bg_extpal[1][i] : hw->obj_extpal[1];
        if (!p || !(dc & (i < 4 ? 0x40000000u : 0x80000000u))) continue;
        mapped |= 1u << (16+i);
        dirty |= ctr_changes(s->ext[i], p, sizeof(s->ext[i]));
    }
    const u32 avatar = avatar_version ? avatar_version() : 0;
    const u32 card = avatar_card_generation ? avatar_card_generation() : 0;
    if (s->avatar != avatar || s->card != card || s->mapped != mapped) {
        *reuse_pixels = 0;
        dirty = 1;
    }
    s->avatar = avatar;
    s->card = card;
    s->mapped = mapped;
    return s->valid && !dirty;
}
