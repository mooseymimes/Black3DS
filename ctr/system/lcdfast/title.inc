/* Title's second engine scrolls BG2 behind the BG3 logo and prompt.
 * The maps share 8bpp characters, including flips, on pages 1..4.
 * Decode an entire wrapped line starting at a tile boundary. Scroll
 * offsets of 1..7 then need only a pointer into the line and one tail. */
static void prism_line(const CtrSubImage *s,unsigned n,u8 *row,unsigned y)
{
    unsigned dx=bw_rd16(s->regs+16+4*n);
    unsigned v=(y+bw_rd16(s->regs+18+4*n))&255;
    const u8 *map=s->pages[0]+(n==2 ? 4096 : 0)+64*(v>>3);
    for (unsigned x=0;x<32;++x) {
        unsigned entry=bw_rd16(map+2*((x+(dx>>3))&31));
        unsigned page=1+((entry>>8)&3),line=(v&7)^(entry&0x800 ? 7 : 0);
        const u8 *src=s->pages[page]+64*(entry&255)+8*line;
        u8 *dst=row+8*x;
        if (!(s->mapped&(1u<<page))) memset(dst,0,8);
        else if (entry&0x400) {
            u32 a=__builtin_bswap32(bw_rd32(src+4)),b=__builtin_bswap32(bw_rd32(src));
            memcpy(dst,&a,4);
            memcpy(dst+4,&b,4);
        } else memcpy(dst,src,8);
    }
    memcpy(row+256,row,8);
}

static int prism_title(CtrSubImage *s,u16 *bg)
{
    unsigned dc=bw_rd32(s->regs);
    if ((dc!=0x11c10 && dc!=0x10c10 && dc!=0x10810) || !(s->mapped&1) ||
        bw_rd32(s->regs+12)!=0x00860287 || bw_rd16(s->regs+REG_BLDCNT)) return 0;
    u8 lower[264]={0},front[264];
    const u8 *a=front+(s->regs[28]&7), *b=lower+(s->regs[24]&7);
    for (unsigned y=0;y<SCREEN_H;++y) {
        if (dc&0x400) prism_line(s,2,lower,y);
        prism_line(s,3,front,y);
        for (unsigned x=0;x<SCREEN_W;++x)
            bg[SCREEN_W*y+x]=a[x] ? 512+a[x] : b[x] ? 768+b[x] : 1024;
    }
    if (dc&0x1000) {
        if (!ctr_panel_render(s,bg,~0u,0)) return 0;
    } else {
        u32 colors[256];
        for (unsigned i=0;i<256;++i)
            put_rgb((u8 *)(colors+i),bgr555(bw_rd16(s->pal+2*i)));
        for (unsigned i=0;i<SCREEN_PX;++i) memcpy(s->rgba+4*i,colors+(bg[i]&255),4);
    }
    s->flags=0;
    ++prism_titles;
    return 1;
}
