/* Continue's two engines both use unscrolled, non-mosaic 4bpp tiles
 * in priority order. Only the rear pair can blend, at EVA 16, EVB 3.
 * The upper panel uses Prism's existing cache. The lower panel already
 * has an independent VRAM snapshot and shares the menu scratch image. */
static unsigned tempo_menus;
unsigned ctr_tempo_menu_count(void)
{
    unsigned count=tempo_menus;
    tempo_menus=0;
    return count;
}

static int tempo_still(const u8 *regs)
{
    return !bw_rd32(regs+16) && !bw_rd32(regs+20) &&
           !bw_rd32(regs+24) && !bw_rd32(regs+28);
}

static int tempo_equal(const u8 *a,const u8 *b,unsigned n)
{
    if (((uintptr_t)a|(uintptr_t)b)&3) return !memcmp(a,b,n);
    return ctr_words_equal((const u32 *)a,(const u32 *)b,n/4);
}

static u32 tempo_color(const u32 *colors,unsigned entry)
{
    u32 px=colors[entry&255];
    return entry&0xf00 ? prism_alpha(px,colors[entry>>8]) : px;
}

/* Decode one 8x8 block at a time so a cursor update or a write to
 * unused character memory doesn't rebuild four complete planes. */
static void tempo_tiles(const u8 *const *pages,const u8 *regs,u16 *top,
                        PrismMenu *saved,const u8 *pal)
{
    static const u8 blank[32];
    unsigned layers=saved ? 4 : 3;
    unsigned changed=0,old=saved && saved->valid==2;
    unsigned offset[4],base[4];
    u32 colors[256];
    for (unsigned i=0;i<layers;++i) {
        unsigned cnt=bw_rd16(regs+8+2*i);
        offset[i]=((cnt>>8)&31)*2048;
        base[i]=((cnt>>2)&15)*16384;
    }
    if (saved) {
        for (unsigned i=0;i<6;++i) {
            const u8 *src=pages[i],*prev=saved->bytes+16384*i;
            if (!old || !src || !tempo_equal(prev,src,16384)) changed|=1u<<i;
        }
        int palette=!old || memcmp(saved->pal,pal,512);
        if (!changed && !palette) return;
        for (unsigned i=0;i<256;++i)
            put_rgb((u8 *)(colors+i),bgr555(bw_rd16(pal+2*i)));
        if (old && palette) {
            /* Keep palette indices across a fade or highlight animation.
             * Reblend only pixels touching a changed palette entry. */
            u8 dirty[256];
            for (unsigned i=0;i<256;++i)
                dirty[i]=bw_rd16(saved->pal+2*i)!=bw_rd16(pal+2*i);
            for (unsigned i=0;i<SCREEN_PX;++i) {
                unsigned rec=top[i];
                if (dirty[rec&255] || ((rec&0xf00) && dirty[rec>>8]))
                    saved->color[i]=tempo_color(colors,rec);
            }
        }
        memcpy(saved->pal,pal,512);
        if (!changed) return;
    }
    for (unsigned tile=0;tile<32*24;++tile) {
        unsigned entry[4];
        const u8 *src[4];
        int draw=!old;
        for (unsigned i=0;i<layers;++i) {
            unsigned pos=offset[i]+tile*2;
            const u8 *map=pages[pos>>14];
            unsigned id=entry[i]=map ? bw_rd16(map+(pos&16383)) : 0;
            unsigned at=base[i]+32*(id&1023);
            const u8 *page=pages[at>>14];
            src[i]=page ? page+(at&16383) : blank;
            if (!draw && (id!=bw_rd16(saved->bytes+pos) ||
                ((changed&(1u<<(at>>14))) && !tempo_equal(src[i],saved->bytes+at,32))))
                draw=1;
        }
        if (!draw) continue;
        for (unsigned y=0;y<8;++y) {
            u32 pixels[4]={0};
            for (unsigned i=0;i<layers;++i) {
                unsigned id=entry[i],v=y^(id&0x800 ? 7 : 0);
                u32 word=bw_rd32(src[i]+4*v);
                if (id&0x400) {
                    word=__builtin_bswap32(word);
                    word=((word&0xf0f0f0f0)>>4)|((word&0x0f0f0f0f)<<4);
                }
                pixels[i]=word;
            }
            unsigned at=((tile>>5)*8+y)*256+(tile&31)*8;
            for (unsigned x=0;x<8;++x) {
                unsigned p=0;
                while (p<layers && !(pixels[p]&(15u<<(4*x)))) ++p;
                unsigned rec=4<<12;
                if (p<layers) {
                    unsigned idx=((pixels[p]>>(4*x))&15)|((entry[p]>>8)&240);
                    unsigned back=p+2==layers ? (pixels[p+1]>>(4*x))&15 : 0;
                    rec=back ? (((entry[p+1]&0xf000)|(back<<8))|idx) : (p<<12)|idx;
                }
                top[at+x]=rec;
                if (saved) saved->color[at+x]=tempo_color(colors,rec);
            }
        }
    }
    if (saved) {
        for (unsigned i=0;i<6;++i) if (changed&(1u<<i)) {
            u8 *dst=saved->bytes+16384*i;
            if (pages[i]) memcpy(dst,pages[i],16384);
            else memset(dst,0,16384);
        }
        saved->valid=2;
    }
}

static int tempo_continue(const Engine *e,u8 *out)
{
    if (reg32(e,8)!=0xda111f00 || reg32(e,12)!=0x1e0bd60a ||
        reg32(e,REG_BLDCNT)!=0x03100844 || !tempo_still(e->io)) return 0;
    PrismMenu *s=prism_buffer();
    if (!s) return 0;
    const G2dHwState *hw=e->hw;
    CtrPanel panel={hw->oam,hw->pal,{0},out,128,2};
    for (unsigned i=0;i<9;++i) panel.pages[i]=hw->obj_page[0][i];
    tempo_tiles(hw->bg_page[0],e->io,s->top,s,hw->pal);
    if (!ctr_panel_draw(&panel,s->top,~0u,s->color)) return 0;
    ++tempo_menus;
    ++prism_menus;
    return 1;
}

static int tempo_lower(CtrSubImage *s,const G2dHwState *hw,u16 *bg)
{
    const u8 *regs=s->regs;
    if (bw_rd32(regs)!=0x00211710 || bw_rd32(regs+8)!=0x1e011f10 ||
        bw_rd16(regs+12)!=0x1d02 || bw_rd32(regs+REG_BLDCNT)!=0x03100442 ||
        !tempo_still(regs)) return 0;
    CtrPanel panel={s->oam,s->pal,{0},s->rgba,128,1};
    for (unsigned i=0;i<8;++i) panel.pages[i]=hw->obj_page[1][i];
    panel.pages[8]=panel.pages[0]; /* Sub OBJ wraps at 128 KiB. */
    tempo_tiles(hw->bg_page[1],regs,bg,NULL,NULL);
    if (!ctr_panel_draw(&panel,bg,~0u,NULL)) return 0;
    s->flags=0;
    return 1;
}
