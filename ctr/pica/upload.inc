/* An unpresented swap can still feed a later capture. Reserve the same
 * PICA allocation as a normal swap, but leave its pixels in row order
 * until a draw consumes it. The decoder may release its source immediately.
 * A replacement discards the snapshot along with the allocation. */
#include "system/crest.h"
static u8 ctr_raw_slot[CACHE_SIZE];
static unsigned ctr_raw_count;

static void ctr_forget_raw(unsigned id)
{
    if (ctr_raw_slot[id]) {
        ctr_raw_slot[id]=0;
        --ctr_raw_count;
    }
}

/* Rearrange two rows together to write whole cache lines. A pair of
 * adjacent 2x2 squares occupies eight consecutive PICA texels. */
static inline void ctr_tile_rows(u32 *out,const u8 *src,unsigned w)
{
    for (unsigned y=0;y<8;y+=2) {
        u32 *row=out+((y&2)*4+(y&4)*8);
        const u8 *p=src+4*y*w;
        for (unsigned x=0;x<w;x+=4,p+=16) {
            u32 *d=row+(x>>3)*64+(x&4)*4;
            u32 a[4],b[4];
            memcpy(a,p,16);
            memcpy(b,p+w*4,16);
            d[0]=__builtin_bswap32(a[0]); d[1]=__builtin_bswap32(a[1]);
            d[2]=__builtin_bswap32(b[0]); d[3]=__builtin_bswap32(b[1]);
            d[4]=__builtin_bswap32(a[2]); d[5]=__builtin_bswap32(a[3]);
            d[6]=__builtin_bswap32(b[2]); d[7]=__builtin_bswap32(b[3]);
        }
    }
}

static void ctr_upload_plain(CachedTexture *slot,const u8 *src,unsigned w,unsigned h)
{
    u32 *dst=slot->tex.data;
    if (ctr_late_skip && w<=256 && w*h>=256) {
        memcpy(dst,src,w*h*4);
        ctr_raw_slot[slot-cache]=1;
        ++ctr_raw_count;
        if (ctr_collect) ++ctr_upload_queued;
        return;
    }
    for (unsigned y=0;y<h;y+=8) ctr_tile_rows(dst+w*y,src+4*w*y,w);
    C3D_TexFlush(&slot->tex);
}

/* Exactly eight rows are contiguous both before and after tiling.
 * Finish in place before either eye reads the texture. No source pointer
 * survives a swap, remap or eviction. */
static void ctr_finish_raw(C3D_Tex *tex)
{
    static u32 scratch[8*256];
    const unsigned id=(CachedTexture *)tex-cache;
    if (!ctr_raw_slot[id]) return;
    u32 *out=tex->data;
    for (unsigned y=0;y<tex->height;y+=8,out+=tex->width*8) {
        memcpy(scratch,out,tex->width*32);
        ctr_tile_rows(out,(const u8 *)scratch,tex->width);
    }
    C3D_TexFlush(tex);
    ctr_forget_raw(id);
    if (ctr_collect) ++ctr_upload_resolved;
}
