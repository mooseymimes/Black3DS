/* Exact sub-screen layouts. Each value is also the mask of the BG pages
 * containing every addressable map and character. The menu uses pages
 * 0-1. Battle text uses 0-1 and 4-7. Battle BG3 replaces BG0/1 with an
 * affine map in 1 and 8bpp characters in 2-5, alongside BG2 in 1,6,7. */
static unsigned ctr_menu_layout(const u8 *regs)
{
    const u32 dc=bw_rd32(regs);
    const unsigned blend=bw_rd16(regs+REG_BLDCNT);
    /* Save's BG2 alpha setting names only BG3 as the second target.
     * BG3 is disabled, so this state and BLDCNT=0 produce the same
     * opaque layers, including semi-transparent objects. */
    if (CTR_PANEL_ACTIVE && dc==0x00011710u && (blend==0 || blend==0x0844) &&
        bw_rd32(regs+8)==0x06050702u && bw_rd32(regs+12)==0x0a030504u)
        return CTR_SAVE_PANEL;
    if (dc==0x00011f10u && bw_rd32(regs+8)==0x8e030b00u &&
        bw_rd32(regs+12)==0x0a038c01u &&
        (!blend || (CTR_PANEL_ACTIVE && bw_rd32(regs+REG_BLDCNT)==0x0a100844u)))
        return CTR_FIELD_MENU;
    if (blend) return 0;
    if (CTR_SUMMIT_ACTIVE && dc==0x00011f10u && bw_rd32(regs+8)==0x1f111e08u &&
        bw_rd32(regs+12)==0x1903da02u) return CTR_BATTLE_INTRO;
    if (bw_rd32(regs+8)==0xc411c011u && bw_rd32(regs+12)==0x8c094818u) {
        if (dc==0x00011713u) return CTR_BATTLE_TEXT;
        if (dc==0x00011c13u) return CTR_BATTLE_AFFINE;
    }
    return 0;
}

/* BG3 is a 512-square, non-wrapping extended affine map. The signed
 * 28-bit origin plus two 16-bit steps across this screen fits in s32.
 * Unsigned shifts put negative coordinates outside the bounds too. */
static void ctr_battle_affine(const CtrSubImage *s,u16 *bg)
{
    const u8 *a=s->regs+REG_BG2PA+16;
    const s32 pa=(s16)bw_rd16(a), pb=(s16)bw_rd16(a+2);
    const s32 pc=(s16)bw_rd16(a+4), pd=(s16)bw_rd16(a+6);
    s32 rx=sign_extend_28(bw_rd32(a+8)), ry=sign_extend_28(bw_rd32(a+12));
    const u8 *map=s->pages[1]+8192;
    for (unsigned y=0;y<SCREEN_H;++y,rx+=pb,ry+=pd) {
        s32 px=rx, py=ry;
        for (unsigned x=0;x<SCREEN_W;++x,px+=pa,py+=pc) {
            unsigned u=(u32)px>>8, v=(u32)py>>8, index=0;
            if ((u|v)<512) {
                unsigned entry=bw_rd16(map+128*(v>>3)+2*(u>>3));
                unsigned col=(u&7)^(entry&0x400 ? 7 : 0);
                unsigned row=(v&7)^(entry&0x800 ? 7 : 0);
                index=s->pages[2+((entry>>8)&3)][64*(entry&255)+8*row+col];
            }
            *bg++=index ? 0x100+index : 4<<8;
        }
    }
}

static int ctr_field_alpha(const CtrSubImage *s,unsigned layout)
{
    return layout==CTR_FIELD_MENU && bw_rd16(s->regs+REG_BLDCNT)==0x0844;
}

static void ctr_menu_background(const CtrSubImage *s,u16 *bg,unsigned layout,unsigned bands)
{
    /* Back to front, with the lower-numbered layer winning ties. Only
     * the two 512x512 battle maps cross both screen-block boundaries. */
    static const unsigned field[]={3,1,2,0}, intro[]={3,2,1,0}, battle[]={1,0,2}, save[]={0,1,2};
    const unsigned *order=layout==CTR_FIELD_MENU ? field :
                          layout==CTR_SAVE_PANEL ? save :
                          layout==CTR_BATTLE_INTRO ? intro : battle;
    unsigned layers=order==battle || order==save ? 3 : 4;
    const int alpha=ctr_field_alpha(s,layout);
    if (layout==CTR_BATTLE_AFFINE) ctr_battle_affine(s,bg);
    else for (unsigned b=0;b<24;++b) if (bands&(1u<<b))
        for (unsigned i=b*2048;i<(b+1)*2048;++i) bg[i]=alpha ? 4<<12 : 4<<8;
    for (unsigned k=layout==CTR_BATTLE_AFFINE ? 2 : 0;k<layers;++k) {
        unsigned n=order[k], cnt=bw_rd16(s->regs+8+2*n);
        unsigned dx=bw_rd16(s->regs+16+4*n), dy=bw_rd16(s->regs+18+4*n);
        unsigned sb=(cnt>>8)&31, cb=(cnt>>2)&15, wide=(cnt>>14)&1;
        const u8 *map=s->pages[sb>>3]+(sb&7)*2048;
        for (unsigned y=0;y<192;++y) {
            if (!(bands&(1u<<(y>>3)))) continue;
            unsigned v=(y+dy)&(cnt&0x8000 ? 511 : 255);
            const u8 *row=map+2048*((v>>8)<<wide)+64*((v>>3)&31);
            for (unsigned x=0;x<256;) {
                unsigned u=(x+dx)&(wide ? 511 : 255);
                unsigned entry=bw_rd16(row+2048*(u>>8)+2*((u>>3)&31));
                unsigned line=(v&7)^(entry&0x800 ? 7 : 0);
                const u8 *src=s->pages[cb+((entry>>9)&1)]+32*(entry&511)+4*line;
                u32 texels=bw_rd32(src);
                if (!texels) { x+=8-(u&7); continue; }
                unsigned flip=entry&0x400 ? 7 : 0;
                unsigned base=((cnt&3)<<8)|((entry>>8)&240);
                for (unsigned col=u&7;col<8 && x<256;++col,++x) {
                    unsigned index=(texels>>(4*(col^flip)))&15;
                    if (!index) continue;
                    unsigned pixel=base+index;
                    if (alpha) {
                        /* Mark BG3 separately from BG1 at the same
                         * priority. Only BG2 directly over BG3 blends. */
                        unsigned under=bg[256*y+x];
                        unsigned tag=n==3 ? 5 : cnt&3;
                        pixel=(pixel&255) | (n==2 && under>>12==5 ?
                              (under&255)<<8 : tag<<12);
                    }
                    bg[256*y+x]=pixel;
                }
            }
        }
    }
    if (ctr_highlight_panel(layout) && CTR_CADENCE_ACTIVE) {
        for (unsigned p=0;p<256;++p) ctr_highlight_bands[p]&=~bands;
        for (unsigned b=0;b<24;++b) if (bands&(1u<<b))
        for (unsigned i=b*2048;i<(b+1)*2048;++i) {
            ctr_highlight_bands[bg[i]&255]|=1u<<(i>>11);
            if (alpha && (bg[i]&0xf00)) ctr_highlight_bands[bg[i]>>8]|=1u<<(i>>11);
        }
    }
}

#include "system/lcdfast/panel.inc"
#include "system/lcdfast/tempo.inc"
#include "system/lcdfast/title.inc"

static int ctr_menu_render(CtrSubImage *s,const G2dHwState *hw,unsigned layout,int reuse,
                           unsigned bands,unsigned bg_edits,int *direct)
{
    static u16 bg[SCREEN_PX];
    /* A title layout never sets the panel reuse flag. The first menu
     * after the title must repaint this shared scratch image. */
    if (!layout) return (CTR_TEMPO_ACTIVE && tempo_lower(s,hw,bg)) ||
                        (CTR_PRISM_ACTIVE && prism_title(s,bg));
    if (!reuse || bg_edits) ctr_menu_background(s,bg,layout,reuse ? bg_edits : ~0u);
    /* Avatar overrides can replace 8bpp colours with per-pixel RGB.
     * Leave these to player_tile even when the base map is cached. */
    if (layout==CTR_BATTLE_AFFINE && avatar_palette_is_player && avatar_recolor_tile8) {
        for (unsigned i=0;i<16;++i) {
            u16 pal[16];
            for (unsigned j=0;j<16;++j) pal[j]=bw_rd16(s->pal+32*i+2*j);
            if (avatar_palette_is_player(pal)) return 0;
        }
    }
    int alpha=ctr_field_alpha(s,layout);
    if (CTR_PANEL_ACTIVE && ctr_panel_render(s,bg,bands,alpha)) {
        *direct=1;
        s->flags=0;
        return 1;
    }
    if (alpha) return 0;
    Engine *e=calloc(1,sizeof(*e));
    if (!e) return 0;
    e->hw=hw;
    e->io=hw->io+REG_SUB_BASE;
    e->dispcnt=bw_rd32(e->io)&~0xf00u;
    e->scale=1;
    e->exp_slot=-1;
    int ok=alloc_engine(e)==0 && build_objs(e)==0 && !e->obj_rgb && !e->unsup;
    if (ok) {
        u32 colors[512];
        for (unsigned i=0;i<512;++i) {
            G2dColor c=bgr555(bw_rd16(s->pal+2*i));
            colors[i]=0xff000000u|c.r|((u32)c.g<<8)|((u32)c.b<<16);
        }
        for (unsigned i=0;i<SCREEN_PX;++i) {
            unsigned index=bg[i]&255, obj=e->obj_index[i];
            if (obj) {
                if (e->obj_src[i] || e->obj_semi[i]) { ok=0; break; }
                if (e->obj_prio[i]<=(bg[i]>>8)) index=256+obj;
            }
            memcpy(s->rgba+4*i,colors+index,4);
        }
        if (ok) s->flags=0;
    }
    engine_free(e);
    free(e);
    return ok;
}
