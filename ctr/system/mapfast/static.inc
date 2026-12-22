/* Fuse adjacent default MAT / SHP commands in the scene bytecode. Use
 * live dictionaries and light parameters on every draw. Map blocks can
 * be reloaded at the same address, and palettes change with the clock. */
extern void (*gMatHandlerTable[])(NNSG3dRS *, u32, const NNSG3dResMatData *, u32);
extern void (*gShpHandlerTable[])(NNSG3dRS *, u32, const NNSG3dResShpData *, u32);

static inline int ctr_map_pair_impl(NNSG3dRS *rs, u32 cmd, int mixed)
{
    if ((NNS_G3D_SBC_BYTE(rs,2)&31u)!=NNS_G3D_SBC_SHP ||
        (rs->flag & (NNS_G3D_RSFLAG_NODE_VISIBLE | NNS_G3D_RSFLAG_OPT_RECORD |
                     NNS_G3D_RSFLAG_OPT_SKIP_SBCDRAW | NNS_G3D_RSFLAG_OPT_NOGECMD))
                 != NNS_G3D_RSFLAG_NODE_VISIBLE ||
        rs->cbVecFunc[NNS_G3D_SBC_MAT] || rs->cbVecFunc[NNS_G3D_SBC_SHP] ||
        gSbcFuncTable[NNS_G3D_SBC_MAT]!=NNSi_G3dFuncSbc_MAT ||
        gSbcFuncTable[NNS_G3D_SBC_SHP]!=NNSi_G3dFuncSbc_SHP ||
        rs->pRenderObj->recMatAnm || (!mixed && rs->pRenderObj->anmMat))
        return 0;
    const u32 id=NNS_G3D_SBC_BYTE(rs,1);
    const u32 sid=NNS_G3D_SBC_BYTE(rs,3);
    const u32 opt=cmd&0xe0u;
    if (id>=64) return 0;
    if (mixed && (rs->pRenderObj->matAnmExist[id>>5] & (1u<<(id&31)))) return 0;
    const NNSG3dResMatData *mat=NNSi_G3dGetMatDataByIdx(rs->pResMat,id);
    if (!mat || (mat->flag&1) ||
        gMatHandlerTable[mat->itemTag]!=NNSi_G3dFuncSbc_MAT_InternalDefault) return 0;

    /* The normal handler retains this entry for flag 0x40, then reuses
     * it for 0x20 and 0x40. Other commands use the transient result. */
    const u32 bit=1u<<(id&31);
    const int cached=(opt==0x20 || opt==0x40) && (rs->isMatCached[id>>5]&bit);
    NNSG3dMatAnmResult *r=(cached || opt==0x40)
        ? &gMatAnmResultScratch[id] : &rs->tmpMatAnmResult;
    if (cached && (r->flag&0x18)) return 0;
    const u32 attr=cached ? r->prmPolygonAttr :
        (NNS_G3dGlb.prmPolygonAttr & ~mat->polyAttrMask) | (mat->polyAttr & mat->polyAttrMask);
    /* A transparent material can have a skipped, unused shape index. */
    if (!(attr&0x1f0000u)) return 0;
    const NNSG3dResShpData *shp=NNSi_G3dGetShpDataByIdx(rs->pResShp,sid);
    if (!shp || gShpHandlerTable[shp->itemTag]!=NNSi_G3dFuncSbc_SHP_InternalDefault)
        return 0;

    /* All guards precede the first mutation. Leave scratch state identical
     * for the next bytecode instruction, including wireframe handling. */
    if (!cached) {
        if (opt==0x40) rs->isMatCached[id>>5]|=bit;
        u32 mask0=gMatColorMaskTable[(mat->flag>>6)&7];
        u32 mask1=gMatColorMaskTable[(mat->flag>>9)&7];
        r->flag=mat->flag&0x20;
        r->prmMatColor0=(NNS_G3dGlb.prmMatColor0 & ~mask0) | (mat->diffAmb & mask0);
        r->prmMatColor1=(NNS_G3dGlb.prmMatColor1 & ~mask1) | (mat->specEmi & mask1);
        r->prmPolygonAttr=attr;
        r->prmTexImage=mat->texImageParam;
        r->prmTexPltt=mat->texPlttBase;
    }
    rs->pMatAnmResult=r;
    rs->currentMat=id;
    rs->flag=(rs->flag|NNS_G3D_RSFLAG_CURRENT_MAT_VALID)&~NNS_G3D_RSFLAG_MAT_TRANSPARENT;
    if (r->flag&0x20) r->prmPolygonAttr&=~0x1f0000u;
    CtrMapShape draw={{r->prmMatColor0,r->prmMatColor1,r->prmPolygonAttr,0x2b2a,
                       r->prmTexImage,r->prmTexPltt},
                      (const u8 *)shp+shp->ofsDisplayList,shp->sizeDisplayList};
#ifdef CTR_NATIVE_MAP
    /* A terrain model can mix an animated water material with many
     * static buildings. This pair already passed the animation bit,
     * callback and scratch-state checks. Submit only this pair before
     * returning to the SDK for the next possibly animated material. */
    if (mixed && CTR_NATIVE_MAP_ACTIVE && draw.bytes>=256 &&
        (r->prmPolygonAttr&0x1f0000u)==0x1f0000u && (attr&15u) && ctr_map_try_run(&draw,1)) {
        NNS_G3D_SBC_ADVANCE(rs,4);
        return 1;
    }
#endif
    NNS_G3dGeBufferOP_N(0x293130,draw.args,6);
    NNS_G3D_SBC_ADVANCE(rs,2);
    NNS_G3dGeSendDL(draw.list,draw.bytes);
    NNS_G3D_SBC_ADVANCE(rs,2);
    return 1;
}

static inline int ctr_map_static_pair(NNSG3dRS *rs,u32 cmd)
{
    return ctr_map_pair_impl(rs,cmd,0);
}
