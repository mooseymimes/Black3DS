/* The cached background stores priority in the high byte. For ordinary
 * 1D tiled sprites the final colour can be written straight into the
 * neutral sub image. Redraw both the old and the new bounds of a moving
 * sprite, replaying *all* overlapping sprites in those bands. */
static u32 ctr_panel_bounds(const u8 *o)
{
    unsigned a=bw_rd16(o),shape=a>>14;
    if ((a&0x300)==0x200 || shape==3) return 0;
    unsigned h=g2d_obj_height(shape,o[3]>>6);
    if ((a&0x300)==0x300) h*=2;
    unsigned start=(a&255)>>3, count=(h+7+(a&7))>>3;
    unsigned bits=(1u<<count)-1;
    return (bits<<start)|(bits>>((-start)&31));
}

static u32 ctr_panel_changes(const u8 *old,const u8 *now)
{
    unsigned bands=0,matrices=0;
    if (CTR_SUMMIT_ACTIVE) {
        for (unsigned i=0;i<128;++i)
            if (bw_rd16(old+8*i+6)!=bw_rd16(now+8*i+6)) matrices|=1u<<(i>>2);
    }
    for (unsigned i=0;i<128;++i,old+=8,now+=8) {
        if ((old[1]&1) && (matrices&(1u<<((old[3]>>1)&31))))
            bands|=ctr_panel_bounds(old);
        if (bw_rd32(old)==bw_rd32(now) && bw_rd16(old+4)==bw_rd16(now+4)) continue;
        bands|=ctr_panel_bounds(old)|ctr_panel_bounds(now);
    }
    return bands&0xffffff;
}

typedef struct {
    const u8 *oam,*pal,*pages[9];
    u8 *rgba;
    unsigned step,alpha;
} CtrPanel;

/* The field menu uses BG2 (priority 1) over BG3 (priority 3), with
 * coefficients 16 and 10. Title and Continue use adjacent priorities. */
enum { CTR_FIELD_BLEND=4 };
static u32 ctr_menu_alpha(unsigned mode,u32 first,u32 second)
{
    if (mode!=CTR_FIELD_BLEND) return prism_alpha(first,second);
    u32 result=0xff000000u;
    g2d_blend_alpha((const u8 *)&first,(const u8 *)&second,16,10,(u8 *)&result);
    return result;
}

/* Alpha menus store the first index and either the layer number in
 * the top nibble or a second palette index. Tiled 4bpp index zero is
 * transparent, so visible second indices always have a low nibble. */
static inline void ctr_panel_pixel(CtrPanel *s,const u32 *colors,unsigned at,
                                   unsigned bg,unsigned p,unsigned a,unsigned obj)
{
    u32 pixel=colors[obj];
    if (s->alpha==CTR_FIELD_BLEND) {
        if (bg&0xf00) {
            /* A sprite in front of BG3 but behind BG2 blocks its blend. */
            if (p>1) pixel=colors[bg&255];
        } else if ((bg>>12)==5 && (a&0x400)) {
            pixel=ctr_menu_alpha(s->alpha,pixel,colors[bg&255]);
        } else if (p>(bg>>12)) return;
    } else if (s->alpha) {
        unsigned priority=(bg&0xf00) ? s->alpha : bg>>12;
        if (p>priority) {
            if (priority!=s->alpha || p!=priority+1) return;
            /* This sprite sits between the alpha layer and its BG
             * target. Restore the unblended first colour. */
            pixel=colors[bg&255];
        } else if ((a&0x400) && priority==s->alpha+1) {
            pixel=prism_alpha(pixel,colors[bg&255]);
        }
    } else if (bg<p*256) return;
    memcpy(s->rgba+4*at,&pixel,4);
}

/* Match g2d_obj_affine_render's signed 8.8 floor and canvas centre.
 * Each signed 16-bit coefficient multiplies a displacement <=64. */
static void ctr_panel_affine(CtrPanel *s,const u16 *bg,const u32 *colors,unsigned bands,
                             unsigned a,unsigned b,unsigned c,unsigned w,unsigned h)
{
    const u8 *matrix=s->oam+32*((b>>9)&31);
    s32 pa=(s16)bw_rd16(matrix+6),pb=(s16)bw_rd16(matrix+14);
    s32 pc=(s16)bw_rd16(matrix+22),pd=(s16)bw_rd16(matrix+30);
    const unsigned cw=w<<((a>>9)&1),ch=h<<((a>>9)&1);
    unsigned bpp8=(a>>13)&1,pal=256+(bpp8 ? 0 : (c>>12)*16);
    unsigned priority=(c>>10)&3;
    for (unsigned y=0;y<ch;++y) {
        unsigned sy=(a+y)&255;
        if (sy>=192 || !(bands&(1u<<(sy>>3)))) continue;
        s32 dy=(s32)y-(s32)ch/2;
        s32 u=(s32)w*128-pa*((s32)cw/2)+pb*dy;
        s32 v=(s32)h*128-pc*((s32)cw/2)+pd*dy;
        for (unsigned x=0;x<cw;++x,u+=pa,v+=pc) {
            unsigned sx=(b+x)&511,tx=(u32)u>>8,ty=(u32)v>>8;
            if (sx>=256 || tx>=w || ty>=h) continue;
            unsigned at=sy*256+sx;
            unsigned pixel=((ty>>3)*w+(tx&~7u)+(ty&7))*8+(tx&7);
            unsigned off=(c&1023)*s->step+(pixel>>!bpp8),page=off>>14;
            if (!s->pages[page]) continue;
            unsigned color=s->pages[page][off&16383];
            if (!bpp8) color=(color>>((tx&1)*4))&15;
            if (color) ctr_panel_pixel(s,colors,at,bg[at],priority,a,pal+color);
        }
    }
}

static int ctr_panel_draw(CtrPanel *s,const u16 *bg,unsigned bands,const u32 *image)
{
    u8 head[4]={128,128,128,128},next[128];
    unsigned palettes=0;
    /* Validate the entire list before changing the cached neutral image.
     * Mosaic, window, bitmap and avatar overrides use build_objs. */
    for (unsigned i=0;i<128;++i) {
        const u8 *o=s->oam+8*i;
        unsigned a=bw_rd16(o);
        if ((a&0x300)==0x200 || (a>>14)==3) continue;
        if (!ctr_panel_supported(a)) return 0;
        if (!(a&0x2000)) palettes|=1u<<(o[5]>>4);
        unsigned priority=(o[5]>>2)&3;
        next[i]=head[priority];
        head[priority]=i;
    }
    if (avatar_palette_is_player && avatar_recolor_tile) {
        for (unsigned p=0;palettes;++p,palettes>>=1) if (palettes&1) {
            u16 pal[16];
            for (unsigned j=0;j<16;++j) pal[j]=bw_rd16(s->pal+512+32*p+2*j);
            if (avatar_palette_is_player(pal)) return 0;
        }
    }
    if (!bands) return 1;
    u32 colors[512];
    for (unsigned i=0;i<512;++i) {
        G2dColor c=bgr555(bw_rd16(s->pal+2*i));
        colors[i]=0xff000000u|c.r|((u32)c.g<<8)|((u32)c.b<<16);
    }
    if (image) {
        if ((const u8 *)image!=s->rgba) memcpy(s->rgba,image,4*SCREEN_PX);
    } else for (unsigned b=0;b<24;++b) if (bands&(1u<<b)) {
        for (unsigned i=b*2048;i<(b+1)*2048;++i) {
            u32 px=colors[bg[i]&255];
            if (s->alpha && (bg[i]&0xf00)) px=ctr_menu_alpha(s->alpha,px,colors[bg[i]>>8]);
            memcpy(s->rgba+4*i,&px,4);
        }
    }

    /* Back to front. A lower OAM index wins ties and OBJ wins a BG tie. */
    for (int p=3;p>=0;--p) for (unsigned i=head[p];i!=128;i=next[i]) {
        const u8 *o=s->oam+8*i;
        if (!(bands&ctr_panel_bounds(o))) continue;
        unsigned a=bw_rd16(o),b=bw_rd16(o+2),c=bw_rd16(o+4);
        unsigned w=g2d_obj_width(a>>14,b>>14),h=g2d_obj_height(a>>14,b>>14);
        if (a&0x100) {
            ctr_panel_affine(s,bg,colors,bands,a,b,c,w,h);
            continue;
        }
        unsigned bpp8=(a>>13)&1,step=4u<<bpp8;
        unsigned pal=256+(bpp8 ? 0 : (c>>12)*16);
        for (unsigned y=0;y<h;++y) {
            unsigned sy=(a+y)&255;
            if (sy>=192 || !(bands&(1u<<(sy>>3)))) continue;
            unsigned v=(b&0x2000) ? h-1-y : y;
            unsigned row=(c&1023)*s->step+((v>>3)*w+(v&7))*step;
            for (unsigned x=0;x<w;x+=8) {
                unsigned sx=(b+x)&511;
                if (sx>=256 && sx<=504) continue;
                unsigned u=(b&0x1000) ? w-8-x : x;
                unsigned off=row+u*step, page=off>>14;
                if (!s->pages[page]) continue;
                const u8 *src=s->pages[page]+(off&16383);
                u32 packed=bw_rd32(src);
                if (!bpp8 && !packed) continue;
                unsigned flip=(b&0x1000) ? 7 : 0;
                for (unsigned j=0;j<8;++j) {
                    unsigned k=j^flip,dx=(sx+j)&511;
                    unsigned color=bpp8 ? src[k] : (packed>>(4*k))&15;
                    if (!color || dx>=256) continue;
                    unsigned at=sy*256+dx;
                    ctr_panel_pixel(s,colors,at,bg[at],p,a,pal+color);
                }
            }
        }
    }
    return 1;
}

static int ctr_panel_render(CtrSubImage *s,const u16 *bg,unsigned bands,int alpha)
{
    CtrPanel panel={s->oam,s->pal,{0},s->rgba,32,alpha ? CTR_FIELD_BLEND : 0};
    for (unsigned i=0;i<3;++i)
        if (s->mapped&(1u<<(8+i))) panel.pages[i]=s->pages[8+i];
    return ctr_panel_draw(&panel,bg,bands,NULL);
}
