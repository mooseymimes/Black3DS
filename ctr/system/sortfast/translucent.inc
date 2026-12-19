/* Alpha 0 is wireframe, 1..30 translucent. Alpha 31 also blends A3I5
 * and A5I3 textures unless the mode is decal (1) or shadow (3). */
static inline int ctr_translucent(const G3dPoly *p)
{
    const u32 a = G3D_ATTR_ALPHA(p->attr);
    if (a != 31) return a != 0;
    return !(G3D_ATTR_MODE(p->attr) & 1u) &&
           ((0x42u >> G3D_TEX_FORMAT(p->teximage)) & 1u);
}
