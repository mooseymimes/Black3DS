/* Lower LCD memory is rotated. Every eight source rows map to ten
 * contiguous words in each of the 320 destination columns. Keep the
 * full-buffer flush after any write, including a partial refresh. */
typedef struct {
    u32 *address;
    unsigned revision[24];
} CtrBandBuffer;
static CtrBandBuffer ctr_band_buffers[2];
static unsigned ctr_band_bypass;

static void ctr_reset_bands(void)
{
    ctr_band_buffers[0].address=ctr_band_buffers[1].address=NULL;
    ctr_band_bypass=0;
}

/* newlib memcmp checks one word per iteration on ARM11. Compare a cache
 * line at a time. memcpy keeps the source alignment/aliasing unrestricted. */
static bool lower_matches(const u8 *src,unsigned first,unsigned end)
{
    for (unsigned i=first;i<end;i+=8) {
        u32 diff=0;
        #pragma GCC unroll 8
        for (unsigned j=0;j<8;++j) {
            u32 word;
            memcpy(&word,src+4*(i+j),sizeof(word));
            diff|=word^lower_image[i+j];
        }
        if (diff) return false;
    }
    return true;
}

static bool ctr_blit_bands(u32 *dst,const u8 *src,const unsigned *bands)
{
    CtrBandBuffer *b=ctr_band_buffers;
    if (b[0].address!=dst && (b[1].address==dst || b[0].address)) ++b;
    unsigned count=0;
    for (unsigned i=0;i<24;++i)
        count+=b->address!=dst || b->revision[i]!=bands[i];
#ifdef __3DS__
    if (ctr_collect) {
        ctr_lcd_possible+=24;
        ctr_lcd_bands+=count>=16 ? 24 : count;
    }
#endif
    if (!count) return false;
    if (count>=16) {
        blit(dst,src,256,0);
    } else {
        unsigned i=0;
        while (i<24) {
            if (b->revision[i]==bands[i]) { ++i; continue; }
            unsigned start=i;
            do ++i; while (i<24 && b->revision[i]!=bands[i]);
            blit_rows(dst,src,256,0,start*2,i*2);
        }
    }
    b->address=dst;
    memcpy(b->revision,bands,sizeof b->revision);
    return true;
}

/* Software menus have no sub-engine revisions. Compare the original
 * RGBA pixels before scaling, using the existing lower-screen snapshot.
 * Each physical backbuffer may have missed a different set of changes. */
static bool ctr_update_bands(u32 *dst,const u8 *src,const unsigned *bands)
{
    static const unsigned *producer;
    static unsigned revisions[24];
    if (producer!=bands) {
        /* DS, native pages and software have independent counters. */
        ctr_reset_bands();
        producer=bands;
    }
    if (bands) return ctr_blit_bands(dst,src,bands);
    if (ctr_band_bypass) {
        --ctr_band_bypass;
        blit(dst,src,256,0);
        return true;
    }
    if (!ctr_band_buffers[0].address) {
        /* First software frame, including a return from HOME. */
        memcpy(lower_image,src,sizeof lower_image);
    } else {
        enum { PIXELS=8*256 };
        unsigned dirty[8],n=0;
        for (unsigned i=0;i<24;++i) {
            if (lower_matches(src,i*PIXELS,(i+1)*PIXELS)) continue;
            dirty[n++]=i;
            if (n==8) {
                /* Dense animation or a fade. Stop comparing now and
                 * let the next three submissions use plain blits. */
                ctr_reset_bands();
                ctr_band_bypass=3;
                blit(dst,src,256,0);
                return true;
            }
        }
        for (unsigned k=0;k<n;++k) {
            unsigned i=dirty[k];
            memcpy(lower_image+i*PIXELS,src+4*i*PIXELS,4*PIXELS);
            if (!++revisions[i]) ctr_reset_bands();
        }
    }
    return ctr_blit_bands(dst,src,revisions);
}
