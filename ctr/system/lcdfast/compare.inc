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
enum { CTR_FIELD_MENU=0x03, CTR_SAVE_PANEL=0x07,
       CTR_BATTLE_INTRO=0x3f, CTR_BATTLE_TEXT=0xf3, CTR_BATTLE_AFFINE=0xfe };
static u32 ctr_highlight_bands[256];

static int ctr_highlight_panel(unsigned layout)
{
    return layout==CTR_FIELD_MENU || layout==CTR_SAVE_PANEL ||
           layout==CTR_BATTLE_INTRO || layout==CTR_BATTLE_TEXT;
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

/* Battle dialogue edits the on-screen tiles a few glyphs at a time.
 * Before updating the snapshot, compare map entries and the selected
 * character rows. Both battle layouts here have fixed 4bpp screen and
 * character bases. Check every alias, including a partial scrolled row. */
static unsigned ctr_hud_edits(const CtrSubImage *s,const G2dHwState *hw,unsigned menu)
{
    for (unsigned i=0;i<8;++i)
        if ((menu&(1u<<i)) && !hw->bg_page[1][i]) return 0xffffffu;
    unsigned edits=0;
    for (unsigned n=0;n<(menu==CTR_BATTLE_TEXT ? 3u : 4u);++n) {
        unsigned cnt=bw_rd16(s->regs+8+2*n), sb=(cnt>>8)&31, cb=(cnt>>2)&15;
        unsigned dx=bw_rd16(s->regs+16+4*n),dy=bw_rd16(s->regs+18+4*n);
        unsigned wide=(cnt>>14)&1, tall=cnt>>15;
        const u8 *old=s->pages[sb>>3]+(sb&7)*2048;
        const u8 *now=hw->bg_page[1][sb>>3]+(sb&7)*2048;
        for (unsigned r=0;r<24+!!(dy&7);++r) {
            unsigned mask=(1u<<r)|((dy&7) ? (1u<<r)>>1 : 0);
            if ((edits&mask)==mask) continue;
            unsigned y=((dy>>3)+r)&(tall ? 63 : 31);
            unsigned row=((y>>5)<<wide)*2048+(y&31)*64;
            for (unsigned j=0;j<32+!!(dx&7);++j) {
                unsigned x=((dx>>3)+j)&(wide ? 63 : 31);
                unsigned off=row+(x>>5)*2048+(x&31)*2;
                unsigned v=bw_rd16(now+off),page=cb+((v>>9)&1),pos=(v&511)*32;
                if (bw_rd16(old+off)!=v ||
                    memcmp(s->pages[page]+pos,hw->bg_page[1][page]+pos,32)) {
                    edits|=mask;
                    break;
                }
            }
        }
    }
    return edits&0xffffffu;
}

/* Known menus may compare only the map and character pages they use.
 * All other layouts retain the full mapped background comparison. */
static int ctr_sub_same(CtrSubImage *s, const G2dHwState *hw, u32 menu, int *reuse_bg,
                        int *reuse_pixels, unsigned *bands, unsigned *bg_edits)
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
            int hud=CTR_SUMMIT_ACTIVE && *reuse_bg && *reuse_pixels &&
                    (menu==CTR_BATTLE_TEXT || menu==CTR_BATTLE_INTRO);
            if (hud) {
                *bg_edits=ctr_hud_edits(s,hw,menu);
                *bands|=*bg_edits;
            }
            ctr_ranges.valid=0;
            for (u32 i = 0; i < 8; ++i) {
                if (menu && !(menu & (1u<<i))) continue;
                const u8 *p = ctr_panel_bg_page(hw,menu,i);
                if (!p) continue;
                mapped |= 1u << i;
                int changed = ctr_changes(s->pages[i], p, sizeof(s->pages[i]));
                dirty |= changed;
                if (changed && !hud) *reuse_bg = 0;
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
