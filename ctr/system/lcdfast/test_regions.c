/* Synthetic two-engine scenes. Write both images and status flags so the
 * host driver can compare the output against an unmodified compositor. */
#include "g2d.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static G2dHwState hw;
static u8 io[0x1070],pal[2048],oam[2048],tiles[131072],sprites[131072];
static u8 gx[256*192*4],main_lcd[sizeof gx],sub_lcd[sizeof gx];
static u32 seed=0xda079d51;

static u8 rand8(void)
{
    seed=seed*1664525u+1013904223u;
    return seed>>24;
}

static void reg(unsigned pos,u32 value)
{
    memcpy(io+pos,&value,sizeof value);
}

int main(int argc,char **argv)
{
    const int timing=argc>1 && !strcmp(argv[1],"timing");
    u32 flags[2];
    hw.io=io;
    hw.pal=pal;
    hw.oam=oam;
    for (unsigned i=0;i<sizeof pal;i++) pal[i]=rand8();
    for (unsigned i=0;i<sizeof tiles;i++) {
        sprites[i]=rand8();
        tiles[i]=(rand8()&1) ? rand8() : 0;
    }
    for (unsigned n=0;n<2;n++) {
        for (unsigned i=0;i<8;i++) {
            hw.bg_page[n][i]=tiles+16384*i;
            hw.obj_page[n][i]=sprites+16384*i;
        }
        for (unsigned i=0;i<128;i++) {
            u8 *a=oam+1024*n+8*i;
            a[0]=i*6;
            a[1]=i<24 ? (i&4) : 2;
            a[2]=11*i;
            a[3]=0x40;
            a[4]=i;
            a[5]=(i&3)<<2;
        }
    }
    reg(0x304,0x820f);
    reg(0x1000,0x00211f10);
    reg(0x1008,0x0d110c00);
    reg(0x100c,0x0f0b0e0a);
    reg(0x1050,0x100d0844);
    for (unsigned scene=0;scene<4;scene++) {
        int summary=scene==1 || scene==3;
        reg(0,summary ? 0x00211f18 : 0x00211f10);
        reg(8,summary ? 0x0c090f18 : 0x4a090f18);
        reg(12,summary ? 0x0e130d12 : 0x0e034c12);
        reg(0x50,summary ? 0x100d1e44 : scene ? 0 : 0x0a100854);
        unsigned frames=timing ? 300 : 90;
        clock_t start=clock();
        for (unsigned i=0;i<frames;i++) {
            /* Scroll across both seams, then back up and diagonally. */
            unsigned d=scene==1 ? (i<36 ? 249+i : i<56 ? 301-i : 511-i/2)&511 : 0;
            reg(0x1c,d*65537);
            reg(0x101c,d*65537);
            reg(0x14,(scene==2 ? 5u : 128u) | (scene==2 ? 3u<<16 : 0));
            memset(gx,0,sizeof gx);
            if (summary && i%9) {
                unsigned x=(i*7)%209;
                for (unsigned row=36;row<84;row++)
                    memset(gx+4*(row*256+x),i%3 ? 255 : 97,48*4);
            }
            if (i%4==0) oam[2]=oam[1026]=i*9;
            if (!timing) {
                if (i%13==0) pal[i*17]^=0x74;
                if (i%11==0) tiles[0x7800+i]^=0x31;
                if (i%17==0) tiles[0x10000+i]^=0xc1;
                if (i%8==0) oam[5]^=12;
                if (i%7==0) oam[1]^=4;
                reg(0x1050,i==18 ? 0x10060844 : 0x100d0844);
                reg(0x6c,i==20 ? 0x4007 : 0);
                reg(0x304,i&1 ? 0x820f : 0x20f);
                memset(main_lcd,0xed,sizeof main_lcd);
                memset(sub_lcd,0x39,sizeof sub_lcd);
            }
            assert(!g2d_hw_render(&hw,gx,main_lcd,sub_lcd,flags));
            if (!timing) {
                fwrite(main_lcd,1,sizeof main_lcd,stdout);
                fwrite(sub_lcd,1,sizeof sub_lcd,stdout);
                fwrite(flags,1,sizeof flags,stdout);
            }
        }
        if (timing) printf("%.2f\n",1e6*(clock()-start)/CLOCKS_PER_SEC/frames);
    }
#ifdef CHECK_MENUS
    unsigned movie,title,menu;
    extern void ctr_prism_lcd_stats(unsigned *,unsigned *,unsigned *);
    ctr_prism_lcd_stats(&movie,&title,&menu);
    assert(menu>=300);
#endif
}
