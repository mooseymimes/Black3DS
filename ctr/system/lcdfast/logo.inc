/* The title's logo screen as two GPU textures (present/gx/title.inc). The
 * sub engine's inputs are compared as usual, except that the rear layer's
 * scroll no longer counts as a change. Shares the snapshot of ctr_sub, and
 * leaves its picture invalid, so the CPU path starts over if it returns. */

static inline unsigned ctr_logo_at(unsigned x,unsigned y)
{
    static const u8 spread[8]={0,1,4,5,16,17,20,21};
    return (x&~7u)*8+(y&~7u)*256+spread[x&7]+2*spread[y&7];
}

static inline u16 ctr_logo_color(unsigned v)
{
    return (u16)(((v&31)<<11)|((v&0x3e0)<<1)|((v&0x7c00)>>9)|1);
}

static void ctr_logo_rear(const CtrSubImage *s,u16 *dst,const u16 *colors)
{
    const u8 *map=s->pages[0]+4096;
    for (unsigned k=0;k<1024;++k) {
        const unsigned entry=bw_rd16(map+2*k),page=1+((entry>>8)&3);
        const unsigned flip=(entry&0x400 ? 7 : 0)|(entry&0x800 ? 56 : 0);
        const u8 *src=s->mapped&(1u<<page) ? s->pages[page]+64*(entry&255) : NULL;
        const unsigned at=ctr_logo_at((k&31)*8,(k>>5)*8);
        for (unsigned i=0;i<64;++i)
            dst[at+ctr_logo_at(i&7,i>>3)]=src ? colors[src[i^flip]] : 0;
    }
}

static int ctr_logo_front(CtrSubImage *s,u16 *dst,u16 *bg,u32 dc)
{
    u32 colors[256];
    u8 row[264];
    const u8 *a=row+(s->regs[28]&7);
    colors[0]=0;
    for (unsigned i=1;i<256;++i) put_rgb((u8 *)(colors+i),bgr555(bw_rd16(s->pal+2*i)));
    for (unsigned y=0;y<SCREEN_H;++y) {
        prism_line(s,3,row,y);
        for (unsigned x=0;x<SCREEN_W;++x) {
            bg[SCREEN_W*y+x]=a[x] ? 512+a[x] : 1024;
            memcpy(s->rgba+4*(SCREEN_W*y+x),colors+a[x],4);
        }
    }
    if (dc&0x1000) {
        CtrPanel panel={s->oam,s->pal,{0},s->rgba,32,0};
        for (unsigned i=0;i<3;++i)
            if (s->mapped&(1u<<(8+i))) panel.pages[i]=s->pages[8+i];
        /* The sprites go over the rear layer whatever it shows. */
        if (!ctr_panel_draw(&panel,bg,~0u,(const u32 *)s->rgba)) return 0;
    }
    for (unsigned y=0;y<SCREEN_H;++y)
        for (unsigned x=0;x<SCREEN_W;++x) {
            const u8 *p=s->rgba+4*(SCREEN_W*y+x);
            dst[ctr_logo_at(x,y)]=p[3] ? (u16)((p[0]>>3)<<11|(p[1]>>3)<<6|(p[2]>>3)<<1|1) : 0;
        }
    return 1;
}

static int ctr_logo_prepare(const G2dHwState *hw,int swapped)
{
    extern int ctr_title_allowed(void), gx_title_open(u16 **,u16 **);
    extern void gx_title_set(unsigned,int,int,unsigned,unsigned,unsigned);
    static u16 bg[SCREEN_PX];
    CtrSubImage *s=&ctr_sub;
    const u8 *regs=hw->io+REG_SUB_BASE;
    const u32 dc=bw_rd32(regs);
    if (!ctr_title_fast || (dc&~0x1400u)!=0x10810 || bw_rd32(regs+12)!=0x00860287 ||
        bw_rd16(regs+REG_BLDCNT) || bw_rd16(regs+REG_MASTER_BRIGHT) ||
        bw_rd16(hw->io+REG_MASTER_BRIGHT) || !hw->bg_page[1][0] || g_gpu_export || g_bg_only ||
        g_shift_x || g_shift_y || g_obj_dx || g_obj_dy || !ctr_title_allowed()) return 0;
    u16 *rear,*front;
    const int opened=gx_title_open(&rear,&front);
    if (!opened) return 0;
    unsigned parts=opened==2 || !ctr_logo_rows ? 3 : 0, mapped=0;
    s->valid=0;
    ctr_obj_plan.valid=0;
    ctr_ranges.valid=0;
    if (ctr_changes(s->pal,hw->pal+1024,512)) parts=3;
    for (unsigned i=0;i<5;++i) {
        const u8 *p=hw->bg_page[1][i];
        if (!p) continue;
        mapped|=1u<<i;
        if (ctr_changes(s->pages[i],p,sizeof s->pages[i])) parts=3;
    }
    if (dc&0x1000) {
        if (ctr_changes(s->oam,hw->oam+1024,sizeof s->oam) ||
            ctr_changes(s->pal+512,hw->pal+1024+512,512)) parts|=2;
        for (unsigned i=0;i<3;++i) {
            const u8 *p=hw->obj_page[1][i];
            if (!p) continue;
            mapped|=1u<<(8+i);
            if (ctr_changes(s->pages[8+i],p,sizeof s->pages[8+i])) parts|=2;
        }
    }
    if ((s->mapped^mapped)&31) parts=3;
    if (s->mapped!=mapped || bw_rd32(s->regs+28)!=bw_rd32(regs+28) ||
        ((bw_rd32(s->regs)^dc)&0x1000)) parts|=2;
    s->mapped=mapped;
    memcpy(s->regs,regs,sizeof s->regs);
    ctr_logo_rows=0;
    if (parts&1) {
        u16 colors[256];
        colors[0]=0;
        for (unsigned i=1;i<256;++i) colors[i]=ctr_logo_color(bw_rd16(s->pal+2*i));
        ctr_logo_rear(s,rear,colors);
    }
    if ((parts&2) && !ctr_logo_front(s,front,bg,dc)) return 0;
    ctr_logo_rows=1;
    const G2dColor c=bgr555(bw_rd16(s->pal));
    gx_title_set(parts,swapped,(dc&0x400)!=0,bw_rd16(regs+24),bw_rd16(regs+26),
                 0xff000000u|c.r|((u32)c.g<<8)|((u32)c.b<<16));
    return 1;
}
