/* Field-only material replacements. The DS texture store, vertex arrays,
 * UVs, depth, ordering and positions for both eyes remain untouched.
 * pica_batch consumes each replacement before the next lookup. */
#include "pica/field_sun.h"
extern unsigned ctr_shadows, ctr_night_glow;

typedef struct CtrFieldFx {
    unsigned active, shadows, glow, night;
    int cast;
} CtrFieldFx;

static CtrFieldFx ctr_field_fx_begin(int views)
{
    if (!views || !(ctr_shadows|ctr_night_glow)) return (CtrFieldFx){0};
    const CtrFieldSun *sun=ctr_field_sun();
    if (!sun || !sun->outdoor) return (CtrFieldFx){0};
    /* Quantize slow solar changes so the PICA texture cache remains useful.
     * The shadow's S axis points right. Cast away from the apparent sun. */
    unsigned night=sun->night>=256 ? 16 : (sun->night+8)/16;
    unsigned glow=ctr_night_glow ? night : 0;
    int east=sun->east;
    if (east>4096) east=4096;
    if (east< -4096) east=-4096;
    int cast=-(east*(16-(int)night))/4096;
    return (CtrFieldFx){ctr_shadows||glow, ctr_shadows, glow, night, cast};
}

/* One soft footprint on the original FLDEFF_SHADOW ground quad. Combine a
 * short dark core at the feet with a lighter, longer cast. Smoothly return
 * to a centred contact shadow at night. Neither reaches outside the quad. */
static const u8 *ctr_fx_shadow(const CtrFieldFx *fx, u64 *hash)
{
    static u8 pixels[16*16*4];
    static unsigned previous;
    unsigned key=17+fx->cast+fx->night*64;
    *hash^=0xabc796d47fc12b9dull+(u64)key*0x9e3779b97f4a7c15ull;
    if (key==previous) return pixels;
    previous=key;
    float side=fx->cast*(1.f/16);
    float day=(16-fx->night)*(1.f/16);
    for (int j=0; j<16; j++) for (int i=0; i<16; i++) {
        float x=i-7.5f, y=j-7.5f;
        float u=x-2.55f*side, v=y-1.65f*day;
        float core=1.f-x*x*.036f-y*y*.067f;
        float cast=1.f-u*u*.040f-v*v*.043f;
        if (core<0.f) core=0.f;
        if (cast<0.f) cast=0.f;
        core=core*(2.f-core)*.73f;
        cast=cast*cast*(3.f-2.f*cast)*(.39f+.32f*day);
        u8 *out=pixels+4*(j*16+i);
        out[0]=26; out[1]=29; out[2]=44;
        out[3]=(u8)((core+cast*(1.f-core))*(212.f+43.f*day)+.5f);
    }
    return pixels;
}

/* Fingerprint decoded TEX0 resources, independent of VRAM relocation and
 * palette slot. Indexed color zero can be opaque or keyed by its draw.
 * A3I5/A5I3 lights are distinguished by their baked alpha gradient too.
 * Require a known image, never infer a light source from scene brightness. */
static unsigned ctr_fx_signature(const G3dTexture *tex)
{
    unsigned h=2166136261u^tex->width^(tex->height<<10)^(tex->format<<20);
    unsigned mask=tex->format==1 || tex->format==6 ? ~0u : 0xffffffu;
    for (unsigned i=0; i<tex->width*tex->height; ++i) {
        u32 c;
        memcpy(&c,tex->rgba+4*i,4);
        h=(((h<<9)|(h>>23))^(c&mask))*16777619u;
    }
    return h;
}

/* The shared building (a/1/7/6) and area (a/0/1/4) TEX0 archives.
 * Exclude poles, unlit shutters, signs, signals and mixed-purpose atlases. */
static int ctr_fx_is_light(const G3dTexture *tex)
{
    switch (ctr_fx_signature(tex)) {
    case 0xc4f96c78u: /* h_mado, including the Nuvema house windows */
    case 0xa294d780u: /* pc_win1 */
    case 0xafba47cbu: /* st1_mado */
    case 0x2e5dec95u: /* lb_win_c.1 */
    case 0xf77bcdadu: /* tt10_win */
    case 0x7fafdbbcu: /* tt10_win01 */
    case 0xf9d91930u: /* pk_l_mado */
    case 0x58d386ddu: /* pk_l_mado2 */
    case 0x824a7a6du: /* pk_l_mado3 */
    case 0x966957edu: /* n_mado2 */
    case 0x2cd307beu: /* c03_slamp01 */
    case 0x079576c7u: /* c03_slamp02, c03_slamp03 */
    case 0x7d6f0243u: /* c4sta_light1 */
    case 0xe5d9e51fu: /* t_light */
    case 0x0a0e8077u: /* gate_light */
    case 0xf7a9087eu: /* gate_light_h1 */
    case 0x8e9f5f3bu: /* bs_lamp */
    case 0x5767b74cu: /* n_light */
    case 0x300f7a07u: /* glow1 */
    case 0x267387b7u: /* light */
        return 1;
    default: return 0;
    }
}

/* Warm highlights and spread a little of their light onto neighbouring
 * texels in the same material. Preserve every alpha byte, including keyed
 * panes and the antialiased edge of a lamp. No full-screen bloom pass. */
static void ctr_fx_halo(const G3dTexture *tex, unsigned level, u8 *out)
{
    static u8 energy[2048];
    const int w=tex->width, h=tex->height;
    for (int i=0; i<w*h; i++) {
        const u8 *c=tex->rgba+4*i;
        unsigned light=(c[0]+2*c[1]+c[2])>>2;
        energy[i]=light>110 ? ((light-110)*c[3])>>8 : 0;
    }
    for (int y=0; y<h; y++) for (int x=0; x<w; x++,out+=4) {
        int i=y*w+x;
        const u8 *c=tex->rgba+4*i;
        unsigned sum=0;
        for (int j=-2; j<=2; j++) {
            if ((unsigned)(y+j)>=(unsigned)h) continue;
            for (int k=-2; k<=2; k++) {
                if ((unsigned)(x+k)>=(unsigned)w) continue;
                sum+=energy[i+j*w+k]*(3-__builtin_abs(j))*(3-__builtin_abs(k));
            }
        }
        unsigned power=(level*(sum/64+energy[i]/2))>>4; /* 0..254 */
        out[0]=c[0]+(((255-c[0])*power)>>8);
        out[1]=c[1]+(((237-(int)c[1])*(int)power)>>8);
        out[2]=c[2]+(((161-(int)c[2])*(int)power)>>8);
        out[3]=c[3];
    }
}

/* Cache both positive and negative matches by the original Eidos content
 * hash. A palette change invalidates the decision. The small ring holds
 * at most 32 KiB of recoloured pixels and owns no game or GPU pointers. */
static const u8 *ctr_fx_glow(const G3dTexture *tex, unsigned level, u64 *hash)
{
    typedef struct { u64 hash; unsigned known, slot; } Match;
    static Match cache[64][4];
    static unsigned victim, next;
    static struct { u64 hash; u8 pixels[2048*4]; } ring[4];
    Match *set=cache[(*hash^(*hash>>32))&63], *match=NULL;
    for (unsigned i=0; i<4; ++i) {
        if (!set[i].known || set[i].hash==*hash) { match=&set[i]; break; }
    }
    if (!match || !match->known) {
        if (!match) match=set+(victim++&3);
        *match=(Match){*hash,1u+ctr_fx_is_light(tex),0};
    }
    if (match->known==1) return tex->rgba;
    *hash^=0x272d5ae070e4c347ull+(u64)level*0x9e3779b97f4a7c15ull;
    if (!match->slot || ring[match->slot-1].hash!=*hash) {
        unsigned slot=next++&3;
        ctr_fx_halo(tex,level,ring[slot].pixels);
        ring[slot].hash=*hash;
        match->slot=slot+1;
    }
    return ring[match->slot-1].pixels;
}

static const u8 *ctr_field_fx_texture(const CtrFieldFx *fx, const G3dPoly *p,
                                      const G3dTexture *tex, u64 *hash)
{
    /* Match the actor effect's layer, poly ID, draw mode, texture format,
     * dimensions and keyed silhouette. Other shadows keep their DS art. */
    if (fx->shadows && (p->attr&0x3f1f40f0u)==0x021300c0u && p->count==4 &&
        tex->format==2 && tex->width==16 && tex->height==16 &&
        !tex->rgba[3] && !tex->rgba[255*4+3] && tex->rgba[136*4+3]==255 &&
        tex->rgba[136*4]==tex->rgba[136*4+1] && tex->rgba[136*4]<128)
        return ctr_fx_shadow(fx,hash);
    if (fx->glow && (p->attr&0x001f4030u)==0x001f0000u &&
        (tex->format==1 || tex->format==2 || tex->format==3 || tex->format==6) &&
        tex->width>=8 && tex->width<=32 && tex->height>=8 && tex->height<=128 &&
        tex->width*tex->height<=2048)
        return ctr_fx_glow(tex,fx->glow,hash);
    return tex->rgba;
}

/* House glass uses a second, dark GX light. Ease those vertices toward
 * emissive white so night tint does not suppress the warm texture. The
 * alpha lane belongs to the original polygon or the haze combiner. */
static void ctr_field_fx_emit(const CtrFieldFx *fx, PicaVertex *buffer, PicaPacked *packed,
                              unsigned first, unsigned end)
{
    unsigned stride=packed ? sizeof(*packed) : sizeof(*buffer);
    u8 *data=packed ? (u8*)packed : (u8*)buffer;
    for (unsigned i=first; i<end; ++i) {
        u8 *rgb=data+(i+1)*stride-4;
        for (int j=0; j<3; ++j)
            rgb[j]+=((255-rgb[j])*fx->glow*13+128)>>8;
    }
}
