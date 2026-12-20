/* gcc -std=c11 -Wall -Wextra -O1 -no-pie -fsanitize=address,undefined \
 *   ctr/present/tests/bands.c -o /tmp/black3ds-bands && /tmp/black3ds-bands */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
enum { PIXELS_PER_BAND=8*256, PIXELS_TOTAL=256*192 };
static u32 lower_image[PIXELS_TOTAL],back[2][PIXELS_TOTAL];
static u8 data[4*PIXELS_TOTAL+1];
static u8 *const pixels=data+1; /* unaligned, reused in place */
static unsigned writes;

/* Track exactly which input rows the scaler gets for each backbuffer.
 * Any stale row is visible to the full-frame comparison after each call. */
static void blit_rows(u32 *dst,const u8 *src,unsigned width,unsigned border,
                      unsigned first,unsigned end)
{
    assert(width==256 && !border && first<end && end<=48);
    assert(!(first%2) && !(end%2));
    unsigned start=first*4*width,count=(end-first)*4*width;
    memcpy(dst+start,src+4*start,4*count);
    writes+=count/PIXELS_PER_BAND;
}

static void blit(u32 *dst,const u8 *src,unsigned width,unsigned border)
{
    blit_rows(dst,src,width,border,0,48);
}

#include "../bands.inc"

static unsigned show(unsigned side,const unsigned *version)
{
    writes=0;
    bool changed=ctr_update_bands(back[side],pixels,version);
    assert(changed==(writes!=0));
    assert(!memcmp(back[side],pixels,4*PIXELS_TOTAL));
    return writes;
}

int main(void)
{
    unsigned gpu[24]={0};
    memset(pixels,19,4*PIXELS_TOTAL);
    assert(show(0,NULL)==24 && show(1,NULL)==24 && !show(0,NULL));
    /* Two independent changes while the other buffer is off screen. */
    pixels[0]^=1;
    assert(show(1,NULL)==1);
    pixels[4*PIXELS_TOTAL-1]^=1;
    assert(show(1,NULL)==1 && show(0,NULL)==2);
    unsigned cursor=0;
    for (unsigned i=0;i<96;++i) {
        pixels[4*(i%24)*PIXELS_PER_BAND+17]^=2;
        unsigned n=show(i%2,NULL);
        assert(n==(i ? 2u : 1u));
        cursor+=n;
    }
    assert(show(0,NULL)==1 && !show(1,NULL));
    /* Revision numbers for different producers may collide. */
    memset(pixels,61,4*PIXELS_TOTAL);
    assert(show(1,gpu)==24 && show(0,gpu)==24 && !show(0,gpu));
    pixels[4*PIXELS_PER_BAND]^=255;
    ++gpu[1];
    assert(show(0,gpu)==1 && show(1,gpu)==1);
    assert(show(0,NULL)==24 && show(1,NULL)==24 && !show(1,NULL));
    /* HOME replaces a physical buffer and invalidates both addresses. */
    memset(back,99,sizeof back);
    ctr_band_buffers[0].address=ctr_band_buffers[1].address=NULL;
    assert(show(0,NULL)==24 && show(1,NULL)==24 && !show(0,NULL));
    /* A dense change abandons the snapshot. Rebuild both buffers even
     * when the image goes static partway through a series of full blits. */
    memset(pixels,128,4*PIXELS_TOTAL);
    for (unsigned i=0;i<6;++i) assert(show(i%2,NULL)==24);
    assert(!show(0,NULL) && !show(1,NULL));
    memset(pixels,255,4*PIXELS_TOTAL);
    assert(show(1,NULL)==24 && ctr_band_bypass);
    assert(show(0,gpu)==24 && !ctr_band_bypass && show(1,gpu)==24);
    ctr_reset_bands();
    assert(show(0,gpu)==24 && show(1,gpu)==24);
    /* A popup and its DS background can have identical revision numbers
     * while the bottom three bands contain different buttons. */
    unsigned native[24];
    memcpy(native,gpu,sizeof native);
    pixels[sizeof pixels-1]^=1;
    assert(show(0,native)==24 && show(1,native)==24 && !show(0,native));
    pixels[sizeof pixels-1]^=1;
    assert(show(1,gpu)==24 && show(0,gpu)==24);
    printf("Menu cursor wrote %u of 2304 bands. Backbuffer, HOME, fade and mode checks passed.\n",cursor);
    return 0;
}
