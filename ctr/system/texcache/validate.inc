#include "system/words.h"
#include "system/summit.h"
#ifdef __3DS__
#include "telemetry.h"
#endif

/* A GX swap consumes a fixed set of texture and palette banks. Eidos
 * already reuses the first lookup of a key throughout that swap. Check
 * overlapping source ranges only once, including writes through pointers
 * not intercepted by the SDK. Any change falls back to the original hash. */
enum {
    CTR_TEX_PAGE = 1024, CTR_PAL_PAGE = 256,
    CTR_TEX_COUNT = TEX_SPACE / CTR_TEX_PAGE,
    CTR_PAGE_COUNT = CTR_TEX_COUNT + PAL_SPACE / CTR_PAL_PAGE
};

typedef struct {
    u32 seen, changed;
} CtrTexPage;

static CtrTexPage ctr_tex_pages[CTR_PAGE_COUNT];
/* A compressed texture can depend on over 256 palette pages. Cache
 * the maximum change stamp for complete 8 KiB blocks during this swap.
 * Partial blocks always use the exact page range. */
enum { CTR_TEX_BLOCK = 8192 };
static CtrTexPage ctr_tex_blocks[(TEX_SPACE+PAL_SPACE)/CTR_TEX_BLOCK];
static u8 *ctr_tex_copy;
static u32 ctr_tex_swap = 1;
static int ctr_tex_unavailable;

static void ctr_tex_advance(void)
{
    if (++ctr_tex_swap) return;
    /* Never let a generation from a previous epoch compare equal. */
    memset(ctr_tex_pages, 0, sizeof ctr_tex_pages);
    memset(ctr_tex_blocks, 0, sizeof ctr_tex_blocks);
    for (u32 i = 0; i < g_n_store; i++) g_store[i].ctr_revision = 0;
    ctr_tex_swap = 1;
}

/* The mapping granularity in dsmem.c is 8 KiB. None of these smaller
 * aligned blocks straddles a mapping boundary, even in a wrapping image. */
static inline u32 ctr_tex_walk(int kind, u32 address, u32 size, u32 revision,int fast)
{
    static const u8 zero[CTR_TEX_PAGE];
    const int pal = kind == BW_VSLOT_TEXPAL;
    const u32 step = pal ? CTR_PAL_PAGE : CTR_TEX_PAGE;
    const u32 space = pal ? PAL_SPACE : TEX_SPACE;
    CtrTexPage *pages = ctr_tex_pages + (pal ? CTR_TEX_COUNT : 0);
    u8 *bytes = ctr_tex_copy + (pal ? TEX_SPACE : 0);
    const u8 *slot = NULL;
    u32 mapped = ~0u;
    /* No matter how large a wrapping image is, only one full traversal
     * of the slot address space is necessary. */
    if (size > space) size = space;
    size += address & (step - 1);
    address &= ~(step - 1);
    for (u32 pos = 0; pos < size; pos += step, address += step) {
        if (address >= space) address -= space;
        CtrTexPage *page = &pages[address / step];
        if (page->seen != ctr_tex_swap) {
            const u32 base = address & ~0x1fffu;
            if (base != mapped) {
                mapped = base;
                slot = bw_vram_slot(kind, base, NULL);
            }
            const u8 *src = slot ? slot + (address - base) : zero;
            u8 *dst = bytes + address;
            if (!page->seen || (fast && !((uintptr_t)src&3) ?
                    !ctr_words_equal((const u32 *)dst,(const u32 *)src,step/4) :
                    memcmp(dst,src,step)!=0)) {
                memcpy(dst, src, step);
                page->changed = ctr_tex_swap;
            }
            page->seen = ctr_tex_swap;
        }
        if (revision < page->changed) revision = page->changed;
    }
    return revision;
}

static inline u32 ctr_tex_range(int kind, u32 address, u32 size, u32 revision)
{
    const int fast=CTR_SUMMIT_ACTIVE;
    if (!fast || size<CTR_TEX_BLOCK)
        return ctr_tex_walk(kind,address,size,revision,fast);
    const int pal=kind==BW_VSLOT_TEXPAL;
    const u32 space=pal ? PAL_SPACE : TEX_SPACE;
    CtrTexPage *blocks=ctr_tex_blocks+(pal ? TEX_SPACE/CTR_TEX_BLOCK : 0);
    if (size>space) size=space;
    u32 prefix=(-address)&(CTR_TEX_BLOCK-1);
    if (prefix) {
        revision=ctr_tex_walk(kind,address,prefix,revision,1);
        address+=prefix;
        size-=prefix;
    }
    while (size>=CTR_TEX_BLOCK) {
        if (address==space) address=0;
        CtrTexPage *block=blocks+address/CTR_TEX_BLOCK;
        if (block->seen!=ctr_tex_swap) {
            /* The stamp belongs only to this block. Do not fold in
             * a preceding image, palette or compressed index range. */
            block->changed=ctr_tex_walk(kind,address,CTR_TEX_BLOCK,0,1);
            block->seen=ctr_tex_swap;
        }
        if (revision<block->changed) revision=block->changed;
        size-=CTR_TEX_BLOCK;
        address+=CTR_TEX_BLOCK;
    }
    if (!size) return revision;
    return ctr_tex_walk(kind,address==space ? 0 : address,size,revision,1);
}

/* Each key always covers the same ranges. Their maximum revision rises
 * whenever any byte in any checked block differs from its previous copy.
 * A change outside the requested span may cost an extra hash, never a
 * stale decode. Zero selects the unchanged Eidos validation path. */
static u32 ctr_texture_revision(u32 fmt, u32 addr, u32 bytes, u32 poff, u32 pbytes)
{
    if (bytes + pbytes < 256 || ctr_tex_unavailable) return 0;
    if (!ctr_tex_copy) {
        ctr_tex_copy = malloc(TEX_SPACE + PAL_SPACE);
        if (!ctr_tex_copy) {
            ctr_tex_unavailable = 1;
            return 0;
        }
    }
    u32 revision = 0;
    if (fmt == G3D_TEXFMT_COMP) {
        u32 blocks = bytes / 6;
        u32 index = 0x20000u + ((addr & 0x1ffffu) >> 1) +
                    (addr >= 0x40000u ? 0x10000u : 0u);
        revision = ctr_tex_range(BW_VSLOT_TEX, index, blocks * 2, revision);
        bytes = blocks * 4;
    }
    revision = ctr_tex_range(BW_VSLOT_TEX, addr, bytes, revision);
    if (pbytes) revision = ctr_tex_range(BW_VSLOT_TEXPAL, poff, pbytes, revision);
    return revision;
}
