/* The gate stacks several wide, scrolling text strips on one quad.
 * Idle strips show a transparent lead-in. Reject only exact index-zero
 * windows in live PAL16 memory, before decoding or binding a texture.
 * The animated strip can move onto the screen on the very next swap. */
static int ctr_strip_empty(const G3dGeom *g,const G3dPoly *p)
{
    /* 1024 x 16, color zero transparent, no texture matrix. Test every
     * row, so neither the vertical wrap mode nor V can hide a texel. */
    if ((p->teximage & 0xfff00000u)!=0x2cf00000u || p->count!=4 ||
        p->first>g->n_idx || g->n_idx-p->first<4) return 0;
    for (unsigned k=0;k<4;++k) {
        const unsigned id=g->idx[p->first+k];
        if (id>=g->n_verts) return 0;
        const G3dVertex *v=g->verts+id;
        if (v->w<=0 || v->ctr_perspective!=1 || (unsigned)v->s>112*16) return 0;
    }
    const unsigned off=(p->teximage&0xffffu)*8;
    const u8 *src=ctr_tex_span(BW_VSLOT_TEX,TEX_SPACE,off,8192);
    if (!src) return 0;
    /* Include texel 112 itself (low nibble) and the opposite edge
     * for repeat. Recheck the live bytes even on a palette-only swap. */
    static const u8 zero[56];
    for (unsigned y=0;y<16;++y,src+=512) {
        if (memcmp(src,zero,sizeof zero) || (src[56]&15) || src[511]) return 0;
    }
    return 1;
}
