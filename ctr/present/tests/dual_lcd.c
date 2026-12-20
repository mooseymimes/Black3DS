#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../pica/pica.h"
typedef uint8_t u8;
#include "../gx/layout.inc"

static uint32_t image[2][320*192],atlas[256*512];
static PicaVertex quad[30];

/* Sample the actual LCD triangles at the screen's rotated pixel centres. */
static void check(unsigned count,unsigned width,unsigned screen)
{
    for (unsigned x=0;x<width*5/4;++x) for (unsigned y=0;y<240;++y) {
        float dx=1-2*(x+.5f)/(width*5/4),dy=1-2*(y+.5f)/240;
        unsigned hits=0;
        for (unsigned j=0;j<count;j+=6) {
            const PicaVertex *p=quad+j;
            if (dx>p[0].y || dx<=p[2].y || dy>p[0].x || dy<=p[1].x) continue;
            float u=p[0].u+(dx-p[0].y)/(p[2].y-p[0].y)*(p[2].u-p[0].u);
            float v=p[0].v+(dy-p[0].x)/(p[1].x-p[0].x)*(p[1].v-p[0].v);
            unsigned tx=(unsigned)(u*256),ty=511-(unsigned)(v*512);
            assert(tx<256 && ty<512);
            assert(atlas[ty*256+tx]==image[screen][((4*y+2)/5)*width+(4*x+2)/5]);
            ++hits;
        }
        assert(hits==1);
    }
}

int main(void)
{
    for (unsigned j=0;j<2;++j) for (unsigned i=0;i<320*192;++i)
        image[j][i]=1+i+j*320*192;
    for (unsigned width=256;width<=320;width+=64) {
        assert(lcd_pack((u8 *)atlas,(u8 *)image[0],width)==width*192/256);
        unsigned count=lcd_packed_quads(quad,width);
        lcd_half_height(quad,count);
        check(count,width,0);
    }
    for (unsigned j=0;j<2;++j) {
        lcd_pack((u8 *)(atlas+j*256*192),(u8 *)image[j],256);
        lcd_quad(quad,0,0,1,1,0,192*j,256,192,256,512);
        check(6,256,j);
    }
    puts("Upper, wide and paired LCD texture coordinates matched all 326400 pixels.");
}
