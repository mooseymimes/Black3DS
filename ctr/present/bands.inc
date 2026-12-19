/* Lower LCD memory is rotated. Every eight source rows map to ten
 * contiguous words in each of the 320 destination columns. Keep the
 * full-buffer flush after any write, including a partial refresh. */
typedef struct {
    u32 *address;
    unsigned revision[24];
} CtrBandBuffer;
static CtrBandBuffer ctr_band_buffers[2];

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
