/* Keep clip-space anchors in the existing dynamic stream. Both eyes
 * add the same translation and UV scroll before projection. This proof
 * covers an entire draw, never part of a strip or a changing pose. */
typedef struct { u32 x,y,z,w,s,t; } CtrMotion;
static struct {
    CtrMotion delta;
    int allow,active;
} ctr_motion;

/* Subtract as words until the range checks have ruled out overflow.
 * The PICA has 16 fraction bits. A signed 16-bit coordinate, its delta
 * and Z-W (at most 17 bits) all stay exact on the fixed-point grid. */
static inline int ctr_motion_begin(const CtrRawVertex *a,const G3dVertex *b,
                                   float du,float dv,float shift)
{
    CtrMotion d={(u32)b->x-a->x,(u32)b->y-a->y,(u32)b->z-a->z,(u32)b->w-a->w,
                 (u32)b->s-a->s,(u32)b->t-a->t};
    if (!(d.x|d.y|d.z|d.w|d.s|d.t) ||
        ((d.x+65536u)|(d.y+65536u)|(d.z+65536u)|(d.w+65536u))>=131072u ||
        ((d.s+65536u)|(d.t+65536u))>=131072u || (shift && d.w)) return 0;
    if (d.s|d.t) {
        /* GX textures are powers of two up to 1024. Check explicitly
         * so a different texture resolver cannot introduce rounding. */
        u32 u,v;
        memcpy(&u,&du,4); memcpy(&v,&dv,4);
        if (((u|v)&0x7fffffu) || du<1.f/16384 || du>1.f ||
            dv<1.f/16384 || dv>1.f) return 0;
    }
    ctr_motion.delta=d;
    return 1;
}

static inline int ctr_motion_corner(const CtrRawVertex *a,const G3dVertex *b,int stereo)
{
    const CtrMotion d=ctr_motion.delta;
    if ((u32)b->x-a->x!=d.x || (u32)b->y-a->y!=d.y ||
        (u32)b->z-a->z!=d.z || (u32)b->w-a->w!=d.w ||
        (u32)b->s-a->s!=d.s || (u32)b->t-a->t!=d.t ||
        memcmp(&a->r,&b->r,4)) return 0;
    /* When a lane is stationary its bit pattern survives unchanged.
     * Keep the original per-corner stereo selector across W motion. */
    if (d.w && stereo && a->perspective==1 && (a->w>0)!=(b->w>0)) return 0;
    if (d.x && (((u32)a->x+65536u)|((u32)b->x+65536u))>=131072u) return 0;
    if (d.y && (((u32)a->y+65536u)|((u32)b->y+65536u))>=131072u) return 0;
    if ((d.z|d.w) && (((u32)a->z+65536u)|((u32)a->w+65536u)|
                      ((u32)b->z+65536u)|((u32)b->w+65536u))>=131072u) return 0;
    if (d.s && (((u32)a->s+32768u)|((u32)b->s+32768u))>=65536u) return 0;
    if (d.t && (((u32)a->t+32768u)|((u32)b->t+32768u))>=65536u) return 0;
    return 1;
}

static inline int ctr_motion_bind(float du,float dv)
{
    const CtrMotion d=ctr_motion.delta;
    return pica_rigid_batch((s32)d.x*(1.f/4096),(s32)d.y*(1.f/4096),
                            (s32)(d.z-d.w)*(1.f/8192),(s32)d.w*(1.f/4096),
                            (s32)d.s*du,-(s32)d.t*dv);
}
