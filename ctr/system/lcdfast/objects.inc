#include "system/cadence.h"

/* Exact 1D panels only. Attribute 2 starts a sprite in 32-byte units.
 * The largest source ends at 1023*32+4096, inside 144 256-byte blocks.
 * Affine double-size affects destination bounds only. The owner of this
 * plan is the single cached sub image in ctr_sub_render. */
static u32 ctr_panel_bounds(const u8 *o);
enum { CTR_OBJ_BLOCKS=144 };
static struct {
    struct { u32 bands; u8 first, end; } run[CTR_OBJ_BLOCKS];
    u32 palette[16], all_palettes;
    unsigned count;
    int valid;
} ctr_obj_plan;

/* With BLDCNT zero there is no second target for a semi-transparent
 * sprite, so it has the normal opaque-sprite priority and colour. */
static int ctr_panel_supported(unsigned a)
{
    unsigned reject=CTR_SUMMIT_ACTIVE ? 0x1c00u : 0x1f00u;
    if (CTR_CADENCE_ACTIVE) reject&=~0x400u;
    return !(a&reject);
}

static int ctr_obj_build(const u8 *o)
{
    u32 touched[CTR_OBJ_BLOCKS]={0};
    ctr_obj_plan.all_palettes=0;
    memset(ctr_obj_plan.palette,0,sizeof ctr_obj_plan.palette);
    for (unsigned i=0;i<128;++i,o+=8) {
        unsigned a=bw_rd16(o);
        if ((a&0x300)==0x200 || a>>14==3) continue;
        if (!ctr_panel_supported(a)) return 0;
        u32 bands=ctr_panel_bounds(o)&0xffffff;
        if (!bands) continue;
        unsigned b=bw_rd16(o+2), c=bw_rd16(o+4);
        unsigned w=g2d_obj_width(a>>14,b>>14), x=b&511;
        if (x>=256 && x+(w<<((a&0x300)==0x300))<=512) continue;
        unsigned h=g2d_obj_height(a>>14,b>>14), bpp8=a&0x2000;
        unsigned start=(c&1023)*32, end=start+((w*h)>>!bpp8);
        for (unsigned k=start>>8;k<(end+255)>>8;++k) touched[k]|=bands;
        if (bpp8) ctr_obj_plan.all_palettes|=bands;
        else ctr_obj_plan.palette[c>>12]|=bands;
    }
    /* Merge adjacent equal sets, without crossing a 16 KiB mapping.
     * Overlapping sources have the union of every user's destination. */
    ctr_obj_plan.count=0;
    for (unsigned i=0;i<CTR_OBJ_BLOCKS;) {
        unsigned mask=touched[i];
        if (!mask) { ++i; continue; }
        unsigned r=ctr_obj_plan.count++;
        ctr_obj_plan.run[r].first=i;
        ctr_obj_plan.run[r].bands=mask;
        do ++i; while (i<CTR_OBJ_BLOCKS && (i&63) && touched[i]==mask);
        ctr_obj_plan.run[r].end=i;
    }
    ctr_obj_plan.valid=1;
    return 1;
}

/* Each copied byte belongs to one run. Bytes outside all runs may be
 * stale until OAM exposes them. Rebuild before reading any new source.
 * Crossing into a different mapping or unsupported mode takes the full
 * snapshot path before that mode can use the cached object pages. */
static int ctr_obj_compare(CtrSubImage *s,const G2dHwState *hw,u32 *mapped,
                           unsigned *bands,unsigned palette,int *dirty)
{
    u32 pages=0;
    for (unsigned i=0;i<3;++i) if (hw->obj_page[1][i]) pages|=1u<<(8+i);
    if ((s->mapped&0xff00)!=pages) return 0;
    if (!ctr_obj_plan.valid && !ctr_obj_build(s->oam)) return 0;
    *mapped|=pages;
    if (palette) {
        *bands|=ctr_obj_plan.all_palettes;
        for (unsigned i=0;palette;++i,palette>>=1)
            if (palette&1) *bands|=ctr_obj_plan.palette[i];
    }
    for (unsigned i=0;i<ctr_obj_plan.count;++i) {
        unsigned start=ctr_obj_plan.run[i].first, page=start>>6;
        const u8 *src=hw->obj_page[1][page];
        if (!src) continue;
        unsigned offset=(start&63)*256, n=(ctr_obj_plan.run[i].end-start)*256;
        u8 *old=s->pages[8+page]+offset;
        src+=offset;
        if ((((uintptr_t)old|(uintptr_t)src)&3) ? !memcmp(old,src,n) :
            ctr_words_equal((const u32 *)old,(const u32 *)src,n/4)) continue;
        memcpy(old,src,n);
        *bands|=ctr_obj_plan.run[i].bands;
        *dirty=1;
    }
    return 1;
}
