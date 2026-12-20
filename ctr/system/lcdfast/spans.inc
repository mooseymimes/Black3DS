#include "system/words.h"

/* Compare the entire tile maps and all characters reachable by them.
 * One bit per 128 bytes covers 4 text tiles or 2 affine tiles. Build
 * only on a repeated panel. Every edit to a map, referenced character
 * or mapping forces the ordinary full-page refresh before composition.
 * Unreferenced characters in the snapshot can therefore be stale only
 * until the next map edit, never when a tile is actually selected. */
static struct {
    struct { u16 begin, end; } run[512];
    unsigned count;
    int valid;
} ctr_ranges;

static void ctr_bg_ranges(const CtrSubImage *s)
{
    u32 used[8*4]={0};
    const u32 dc=bw_rd32(s->regs);
    for (unsigned n=0;n<4;++n) {
        if (!(dc&(0x100u<<n))) continue;
        unsigned cnt=bw_rd16(s->regs+8+2*n);
        unsigned sb=(cnt>>8)&31, cb=(cnt>>2)&15;
        unsigned affine=n==3 && (dc&7)==3;
        /* BG3 in this mode is a 512-square extended affine map.
         * None of the accepted screen maps cross a page boundary. */
        unsigned blocks=affine ? 4 : 1u<<(((cnt>>14)&1)+(cnt>>15));
        const u8 *map=s->pages[sb>>3]+(sb&7)*2048;
        for (unsigned b=sb;b<sb+blocks;++b)
            used[b>>1]|=0xffffu<<((b&1)*16);
        for (unsigned j=0;j<blocks*1024;++j) {
            unsigned tile=bw_rd16(map+2*j)&1023;
            unsigned bit=cb*128+(tile>>(2-affine));
            used[bit>>5]|=1u<<(bit&31);
        }
    }
    ctr_ranges.count=0;
    for (unsigned base=0;base<1024;base+=128) {
        /* Never merge across separately mapped VRAM pages. */
        unsigned i=base;
        while (i<base+128) {
            if (!(used[i>>5]&(1u<<(i&31)))) { ++i; continue; }
            unsigned r=ctr_ranges.count++;
            ctr_ranges.run[r].begin=i;
            do ++i; while (i<base+128 && (used[i>>5]&(1u<<(i&31))));
            ctr_ranges.run[r].end=i;
        }
    }
    ctr_ranges.valid=1;
}

/* BG1 and BG2 of the Save prompt can address a second character page
 * beyond the mapped 32 KiB. Match gather()'s zeroes on both the initial
 * snapshot and subsequent comparisons, including live remaps. */
static const u8 *ctr_panel_bg_page(const G2dHwState *hw,unsigned menu,unsigned page)
{
    static const u8 empty[G2D_HW_PAGE_SIZE] __attribute__((aligned(4)));
    const u8 *p=hw->bg_page[1][page];
    return !p && menu==CTR_SAVE_PANEL && page==2 ? empty : p;
}

static int ctr_bg_unchanged(const CtrSubImage *s,const G2dHwState *hw,unsigned menu)
{
    for (unsigned i=0;i<8;++i)
        if ((menu&(1u<<i)) && !ctr_panel_bg_page(hw,menu,i)) return 0;
    if (!ctr_ranges.valid) ctr_bg_ranges(s);
    for (unsigned i=0;i<ctr_ranges.count;++i) {
        unsigned start=ctr_ranges.run[i].begin;
        unsigned page=start>>7,offset=(start&127)*128;
        unsigned n=(ctr_ranges.run[i].end-start)*128;
        const u8 *a=s->pages[page]+offset,*b=ctr_panel_bg_page(hw,menu,page)+offset;
        if (((uintptr_t)a|(uintptr_t)b)&3) {
            if (memcmp(a,b,n)) return 0;
        } else if (!ctr_words_equal((const u32 *)a,(const u32 *)b,n/4)) return 0;
    }
    return 1;
}
