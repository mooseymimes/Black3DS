/* BOX_TEST has one output and two inputs beyond the six box coordinates:
 * the current clip matrix and the wide projection flag. Resolve the clip
 * cache on every call, including hits, to preserve its dirty state. */
#include "system/blockdraw/options.h"
#include "system/cadence.h"
#include "telemetry.h"
typedef struct {
    u32 box[3],result;
    fx32 clip[16];
    u32 mode;
} CtrBlockBox;

static CtrBlockBox *ctr_block_probe(const u32 *par,const G3dMtx *clip)
{
    static CtrBlockBox slots[128][2];
    static u8 victim[128];
    const fx32 *m=clip->m;
    u32 x=(u32)m[12]+3u*(u32)m[13]+5u*(u32)m[14];
    x^=(u32)m[0]^par[0]^par[1]^par[2];
    unsigned bucket=(x*0x9e3779b9u)>>25;
    u32 mode=eidos3ds_wide ? 2 : 1;
    if (ctr_collect) ++ctr_block_tests;
    for (unsigned i=0;i<2;i++) {
        CtrBlockBox *cached=&slots[bucket][i];
        if (cached->mode==mode && !memcmp(cached->box,par,sizeof cached->box) &&
            !memcmp(cached->clip,m,sizeof cached->clip)) {
            if (ctr_collect) ++ctr_block_hits;
            victim[bucket]=i^1;
            g_hw.box_result=cached->result;
            return NULL;
        }
    }
    CtrBlockBox *entry=&slots[bucket][victim[bucket]];
    victim[bucket]^=1;
    memcpy(entry->box,par,sizeof entry->box);
    memcpy(entry->clip,m,sizeof entry->clip);
    entry->mode=mode;
    return entry;
}

/* Generate the same eight clip-space corners as g3d_mtx_xform. Keep
 * products unshifted until the final sum so that negative and subpixel
 * coordinates retain the exact carry across a box edge. The inputs are
 * signed 16-bit dimensions and coordinates, so these sums fit in s64. */
static inline int ctr_block_corners(s64 c[8][4],const fx32 *m,
                                    fx32 x,fx32 y,fx32 z,fx32 w,fx32 h,fx32 d)
{
    s64 base[4];
    for (unsigned i=0;i<4;i++) {
        base[i]=(s64)x*m[i]+(s64)y*m[i+4]+(s64)z*m[i+8];
        c[0][i]=(fx32)((base[i]>>FX32_SHIFT)+m[i+12]);
    }
    if (eidos3ds_wide) c[0][0]=c[0][0]*128/(CTR_WIDTH/2+3);
    const s64 limit=c[0][3];
    if (c[0][0]>=-limit && c[0][0]<=limit && c[0][1]>=-limit && c[0][1]<=limit &&
        c[0][2]>=-limit && c[0][2]<=limit) return 1;
    for (unsigned i=0;i<4;i++) {
        const s64 a=base[i],b=(s64)w*m[i],e=(s64)h*m[i+4],f=(s64)d*m[i+8];
        const fx32 t=m[i+12];
        c[1][i]=(fx32)(((a+b)>>FX32_SHIFT)+t);
        c[2][i]=(fx32)(((a+e)>>FX32_SHIFT)+t);
        c[3][i]=(fx32)(((a+b+e)>>FX32_SHIFT)+t);
        c[4][i]=(fx32)(((a+f)>>FX32_SHIFT)+t);
        c[5][i]=(fx32)(((a+b+f)>>FX32_SHIFT)+t);
        c[6][i]=(fx32)(((a+e+f)>>FX32_SHIFT)+t);
        c[7][i]=(fx32)(((a+b+e+f)>>FX32_SHIFT)+t);
    }
    if (eidos3ds_wide)
        for (unsigned i=1;i<8;i++) c[i][0]=c[i][0]*128/(CTR_WIDTH/2+3);
    return 0;
}

/* An inside corner survives all six planes. Use the first vertex of one
 * face so the original clipper's fixed capacity can never discard it.
 * If every corner violates a single plane the interpolated edges still
 * violate it: floor preserves an integral separation of at least one
 * between x and w, and rounding both down cannot increase x+w. */
static int ctr_block_bound(s64 c[8][4])
{
    u32 common=63;
    for (u32 i=0;i<8;++i) {
        const s64 x=c[i][0],y=c[i][1],z=c[i][2],w=c[i][3];
        u32 mask=(x < -w) | ((x>w)<<1) | ((y < -w)<<2) |
                 ((y>w)<<3) | ((z < -w)<<4) | ((z>w)<<5);
        if (!mask && (i==0 || i==1 || i==2 || i==4)) return 1;
        common&=mask;
        if (!common && i>=4) break;
    }
    return common ? 0 : -1;
}
