/* Only the battle status layers use this cache. build_objs consumes 1D
 * tiles in 64-byte units here, so the largest legal input ends at
 * 1023*64 + 64*64. The existing objects[] image survives between draws.
 * Remember only the OBJ tile spans referenced by the current OAM. */
typedef struct CtrBattleObjCache {
    u8 oam[1024], palette[512], tiles[68*1024];
    struct { u32 offset, size; } span[128];
    u32 count, mapped, avatar, card;
    int valid, priority;
    u8 mosaic;
} CtrBattleObjCache;

static CtrBattleObjCache ctr_battle_obj;

#include "system/sprint.h"

/* Normal, 1D battle OBJs can be clipped and flipped by PICA. Keep the
 * original renderer for affine, blended, bitmap, mosaic, avatar and
 * filtered output. Do not consume extra VRAM or pre-render a screen
 * of indices. A failed plan has not touched the previous OBJ image. */
static int ctr_sprint_objects(const G2dHwState *hw,u32 dc,PicaBattle *out)
{
    static PicaObjBatch q;
    if (!CTR_SPRINT_ACTIVE || !out->enabled || (dc&~0xf00u)!=0x00111018u ||
        g_shared_main || g_obj_dx || g_obj_dy) return 0;
    unsigned tx=0,ty=0,row=0,bytes=0,palettes=0;
    q.n=0;
    for (unsigned i=0;i<128;++i) {
        const u8 *o=hw->oam+8*i;
        unsigned a=bw_rd16(o),shape=a>>14;
        if ((a&0x300)==0x200 || shape==3) continue;
        if (a&0x1d00) return 0;
        unsigned b=bw_rd16(o+2),c=bw_rd16(o+4);
        unsigned w=g2d_obj_width(shape,b>>14),h=g2d_obj_height(shape,b>>14);
        unsigned x=b&511,y=a&255;
        if ((x>=256 && x+w<=512) || (y>=192 && y+h<=256)) continue;
        if (c&0x800) return 0;
        if (tx+w>256) { ty+=row; row=tx=0; }
        bytes+=(w*h)>>!(a&0x2000);
        if (ty+h>256 || bytes>SCREEN_PX) return 0;
        if (!(a&0x2000)) palettes|=1u<<(c>>12);
        q.item[q.n++]=(PicaObj){a,b,c,w,h,tx,ty};
        tx+=w;
        if (h>row) row=h;
    }
    if (!q.n || !pica_sprint_ready()) return 0;
    if (avatar_palette_is_player && avatar_recolor_tile) {
        for (unsigned i=0;palettes;++i,palettes>>=1) if (palettes&1) {
            u16 pal[16];
            for (unsigned k=0;k<16;++k) pal[k]=bw_rd16(hw->pal+512+32*i+2*k);
            if (avatar_palette_is_player(pal)) return 0;
        }
    }
    for (unsigned i=0;i<5;++i) q.pages[i]=hw->obj_page[0][i];
    out->quads=&q;
    out->palette=hw->pal+512;
    return 1;
}

static int ctr_battle_obj_hit(const G2dHwState *hw, u32 dc)
{
    const CtrBattleObjCache *s = &ctr_battle_obj;
    if (!s->valid || (dc & ~0xf00u) != 0x00111018u ||
        g_shared_main || g_obj_dx || g_obj_dy ||
        s->mosaic != hw->io[REG_MOSAIC + 1] ||
        memcmp(s->oam, hw->oam, sizeof(s->oam)) ||
        memcmp(s->palette, hw->pal + 0x200, sizeof(s->palette)) ||
        s->avatar != (avatar_version ? avatar_version() : 0) ||
        s->card != (avatar_card_generation ? avatar_card_generation() : 0))
        return 0;
    for (u32 i = 0; i < s->count; ++i) {
        u32 off = s->span[i].offset, left = s->span[i].size;
        while (left) {
            u32 page = off / G2D_HW_PAGE_SIZE, in = off % G2D_HW_PAGE_SIZE;
            u32 n = G2D_HW_PAGE_SIZE - in;
            const u8 *p = hw->obj_page[0][page];
            if (n > left) n = left;
            /* gather() fills an unmapped page with zeros. A remap to
             * another bank still needs an exact comparison of the bytes. */
            if (!!(s->mapped & (1u << page)) != (p != NULL) ||
                (p && memcmp(s->tiles + off, p + in, n))) return 0;
            off += n;
            left -= n;
        }
    }
    return 1;
}

static void ctr_battle_obj_save(const Engine *e, int priority)
{
    CtrBattleObjCache *s = &ctr_battle_obj;
    const G2dHwState *hw = e->hw;
    if (e->dispcnt != 0x00111018u || g_shared_main || g_obj_dx || g_obj_dy) return;
    s->count = 0;
    for (u32 i = 0; i < 128; ++i) {
        const u8 *ent = hw->oam + 8*i;
        u32 a0 = bw_rd16(ent), shape = a0 >> 14;
        if ((a0 & 0x300u) == 0x200u || shape == 3) continue;
        if ((a0 & 0xc00u) == 0xc00u) return; /* bitmap layout */
        u32 size = bw_rd16(ent + 2) >> 14;
        u32 off = (bw_rd16(ent + 4) & 0x3ffu) * 64;
        u32 len = g2d_obj_width(shape, size) * g2d_obj_height(shape, size);
        if (!(a0 & 0x2000u)) len /= 2;
        if (len > sizeof(s->tiles) - off) return;
        /* Adjacent cells often share one continuous run of tiles. */
        if (s->count && s->span[s->count-1].offset + s->span[s->count-1].size == off)
            s->span[s->count-1].size += len;
        else {
            s->span[s->count].offset = off;
            s->span[s->count++].size = len;
        }
    }
    for (u32 i = 0; i < s->count; ++i) {
        u32 off = s->span[i].offset;
        memcpy(s->tiles + off, e->objv + off, s->span[i].size);
    }
    s->mapped = 0;
    for (u32 i = 0; i * G2D_HW_PAGE_SIZE < sizeof(s->tiles); ++i)
        if (hw->obj_page[0][i]) s->mapped |= 1u << i;
    memcpy(s->oam, hw->oam, sizeof(s->oam)); /* includes affine matrices */
    memcpy(s->palette, hw->pal + 0x200, sizeof(s->palette));
    s->avatar = avatar_version ? avatar_version() : 0;
    s->card = avatar_card_generation ? avatar_card_generation() : 0;
    s->mosaic = hw->io[REG_MOSAIC + 1];
    s->priority = priority;
    s->valid = 1;
}
