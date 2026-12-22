/* The texel loops of g3d_texture_decode. The original resolves the palette,
 * divides each channel and stores four bytes for every texel. Resolve the
 * palette once and store whole words. Bytes in memory stay R, G, B, A. */
#define TF_C(c) ((u8)((c)*255u/31u))
#define TF_4(c) TF_C(c),TF_C(c+1),TF_C(c+2),TF_C(c+3)
static const u8 tf_level[32]={TF_4(0u),TF_4(4u),TF_4(8u),TF_4(12u),TF_4(16u),TF_4(20u),TF_4(24u),TF_4(28u)};
#undef TF_4
#undef TF_C

static inline u32 tf_bgr(u32 v)
{
    return tf_level[v&31] | (u32)tf_level[(v>>5)&31]<<8 | (u32)tf_level[(v>>10)&31]<<16;
}

/* Entries past the end are magenta, as in pal_color. */
static void tf_palette(u32 *out,u32 n,const u8 *pal,u32 bytes,u32 alpha)
{
    for (u32 i=0;i<n;++i)
        out[i]=alpha | (pal && i*2+1<bytes ? tf_bgr(pal[i*2]|(u32)pal[i*2+1]<<8) : 0xff00ffu);
}

/* Little-endian only, like the console. Zero leaves the format to the caller. */
static int tf_decode(u32 *out,u32 format,u32 n,const u8 *src,const u8 *pal,u32 bytes,int clear)
{
    u32 color[256],alpha[32],v,i=0;
    switch (format) {
    case G3D_TEXFMT_DIRECT:
        for (;i<n;++i) {
            v=src[i*2]|(u32)src[i*2+1]<<8;
            out[i]=tf_bgr(v)|(v&0x8000u ? 0xff000000u : 0);
        }
        return 1;
    case G3D_TEXFMT_A3I5:
        tf_palette(color,32,pal,bytes,0);
        for (v=0;v<8;++v) alpha[v]=(v*255/7)<<24;
        for (;i+4<=n;i+=4,out+=4) {
            memcpy(&v,src+i,4);
            out[0]=color[v&31]|alpha[(v>>5)&7];
            out[1]=color[(v>>8)&31]|alpha[(v>>13)&7];
            out[2]=color[(v>>16)&31]|alpha[(v>>21)&7];
            out[3]=color[(v>>24)&31]|alpha[v>>29];
        }
        for (;i<n;++i) *out++=color[src[i]&31]|alpha[src[i]>>5];
        return 1;
    case G3D_TEXFMT_A5I3:
        tf_palette(color,8,pal,bytes,0);
        for (v=0;v<32;++v) alpha[v]=(u32)tf_level[v]<<24;
        for (;i+4<=n;i+=4,out+=4) {
            memcpy(&v,src+i,4);
            out[0]=color[v&7]|alpha[(v>>3)&31];
            out[1]=color[(v>>8)&7]|alpha[(v>>11)&31];
            out[2]=color[(v>>16)&7]|alpha[(v>>19)&31];
            out[3]=color[(v>>24)&7]|alpha[v>>27];
        }
        for (;i<n;++i) *out++=color[src[i]&7]|alpha[src[i]>>3];
        return 1;
    case G3D_TEXFMT_PAL256:
        tf_palette(color,256,pal,bytes,0xff000000u);
        if (clear) color[0]&=0xffffffu;
        for (;i+4<=n;i+=4,out+=4) {
            memcpy(&v,src+i,4);
            out[0]=color[v&255];
            out[1]=color[(v>>8)&255];
            out[2]=color[(v>>16)&255];
            out[3]=color[v>>24];
        }
        for (;i<n;++i) *out++=color[src[i]];
        return 1;
    case G3D_TEXFMT_PAL16:
        tf_palette(color,16,pal,bytes,0xff000000u);
        if (clear) color[0]&=0xffffffu;
        for (;i+8<=n;i+=8,out+=8) {
            memcpy(&v,src+i/2,4);
            out[0]=color[v&15];
            out[1]=color[(v>>4)&15];
            out[2]=color[(v>>8)&15];
            out[3]=color[(v>>12)&15];
            out[4]=color[(v>>16)&15];
            out[5]=color[(v>>20)&15];
            out[6]=color[(v>>24)&15];
            out[7]=color[v>>28];
        }
        for (;i<n;++i) *out++=color[(src[i/2]>>((i&1)*4))&15];
        return 1;
    case G3D_TEXFMT_PAL4:
        tf_palette(color,4,pal,bytes,0xff000000u);
        if (clear) color[0]&=0xffffffu;
        for (;i+8<=n;i+=8,out+=8) {
            v=src[i/4]|(u32)src[i/4+1]<<8;
            out[0]=color[v&3];
            out[1]=color[(v>>2)&3];
            out[2]=color[(v>>4)&3];
            out[3]=color[(v>>6)&3];
            out[4]=color[(v>>8)&3];
            out[5]=color[(v>>10)&3];
            out[6]=color[(v>>12)&3];
            out[7]=color[v>>14];
        }
        for (;i<n;++i) *out++=color[(src[i/4]>>((i&3)*2))&3];
        return 1;
    default:
        return 0;
    }
}
