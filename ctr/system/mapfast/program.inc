/* Single-node field scenery. Cache only the script, never model addresses
 * or render data. The map streamer reuses storage and lighting is live. */
extern int ctr_collect;
extern unsigned ctr_vista_models,ctr_vista_hits,ctr_vista_shapes,ctr_vista_fallback;
unsigned ctr_vista_in_map;
extern void NNSi_G3dGetJointScaleBasic(NNSG3dJntAnmResult *,const fx32 *,
                                     const NNSG3dSbcNodeDesc *,u32);
extern void NNSi_G3dSendJointSRTBasic(NNSG3dJntAnmResult *);

extern int NNSi_G3dAnmBlendMat(void *,const NNSG3dAnmObj *,u32);
enum { CTR_VISTA_MAX=32 };
typedef struct {
    u8 code[144],length,store,count;
    struct { u8 mat,shape; } pair[CTR_VISTA_MAX];
} CtrVistaScript;

static void ctr_vista_compile(CtrVistaScript *p,const u8 *code,unsigned n)
{
    p->length=n;
    __builtin_memcpy(p->code,code,n);
    p->count=0;
    /* NODEDESC 0 with optional store to slot zero, visible NODE, POSSCALE. */
    if ((code[0]!=6 && code[0]!=0x26) || code[1] || code[2] || code[3]) return;
    p->store=code[0]==0x26;
    if (p->store && code[4]) return;
    unsigned at=4+p->store;
    if (code[at]!=2 || code[at+1] || code[at+2]!=1 || code[at+3]!=11) return;
    at+=4;
    unsigned count=0;
    while (at+4<=n && code[at]==4 && code[at+2]==5) {
        if (count==CTR_VISTA_MAX) return;
        p->pair[count].mat=code[at+1];
        p->pair[count++].shape=code[at+3];
        at+=4;
    }
    if (at+2>n || code[at]!=0x2b || code[at+1]!=1) return;
    for (at+=2;at<n;at++) if (code[at]) return;
    p->count=count;
}

static inline void ctr_vista_scale(u32 value)
{
    u32 scale[3]={value,value,value};
    NNS_G3dGeBufferOP_N(0x1b,scale,3);
}

static const CtrVistaScript *ctr_vista_plan(NNSG3dRenderObj *obj,int *hit)
{
    if (obj->flag || obj->ptrSbc || obj->cbFunc || obj->cbInitFunc ||
        obj->anmJnt || obj->anmVis || obj->recJntAnm || obj->recMatAnm)
        return 0;
    const NNSG3dResMdl *m=obj->resMdl;
    if (!m || m->info.scalingRule || m->ofsSbc<sizeof(*m) || m->ofsMat<=m->ofsSbc ||
        m->ofsShp<=m->ofsMat || m->ofsShp>=m->size) return 0;
    const u8 *code=(const u8 *)m+m->ofsSbc;
    unsigned n=m->ofsMat-m->ofsSbc;
    /* The same town has several equal-length models with different
     * material orders. Hash the first pair and probe both ways. */
    static CtrVistaScript cache[32][2];
    static u8 replace[32];
    if (n<14 || n>sizeof(cache[0][0].code)) return 0;
    unsigned key=((n>>2)+code[0]+code[9]*3u+code[10]*7u+code[12]*11u)&31;
    unsigned way=replace[key]^1;
    CtrVistaScript *p=&cache[key][way];
    if (p->length!=n || __builtin_memcmp(p->code,code,n)) {
        way^=1;
        p=&cache[key][way];
        *hit=p->length==n && !__builtin_memcmp(p->code,code,n);
        if (!*hit) ctr_vista_compile(p,code,n);
    } else *hit=1;
    replace[key]=way^1;
    if (!p->count ||
        gSbcFuncTable[1]!=NNSi_G3dFuncSbc_RET ||
        gSbcFuncTable[2]!=(NNSG3dSbcFunc)NNSi_G3dFuncSbc_NODE ||
        gSbcFuncTable[4]!=NNSi_G3dFuncSbc_MAT ||
        gSbcFuncTable[5]!=NNSi_G3dFuncSbc_SHP ||
        gSbcFuncTable[6]!=NNSi_G3dFuncSbc_NODEDESC ||
        gSbcFuncTable[11]!=NNSi_G3dFuncSbc_POSSCALE ||
        gJntScaleFuncTable[0]!=NNSi_G3dGetJointScaleBasic ||
        gJntMtxFuncTable[0]!=(NNSG3dFuncJntMtx)NNSi_G3dSendJointSRTBasic ||
        gMatHandlerTable[0]!=NNSi_G3dFuncSbc_MAT_InternalDefault ||
        gShpHandlerTable[0]!=NNSi_G3dFuncSbc_SHP_InternalDefault) return 0;
    const NNSG3dResNodeData *node=NNSi_G3dGetNodeDataByIdx(&m->nodeInfo,0);
    if (!node || (node->flag&7)!=7) return 0;
    return p;
}

/* The terrain itself can have a water or palette animation attached.
 * Keep the SDK's initialized state for these draws. Only fuse a pair
 * when its own material bit is clear. The original handlers still own
 * animation, texture matrices, transparency and all their side effects. */
static int ctr_vista_mixed(NNSG3dRS *rs)
{
    NNSG3dRenderObj *obj=rs->pRenderObj;
    if (!obj->anmMat || obj->funcBlendMat!=(NNSG3dFuncBlendMat)NNSi_G3dAnmBlendMat) return 0;
    int hit;
    const CtrVistaScript *p=ctr_vista_plan(obj,&hit);
    if (!p) return 0;
    /* Never hold a cache entry across an animation callback. */
    const unsigned pairs=p->count;
    NNSi_G3dFuncSbc_NODEDESC(rs,p->store ? 0x20 : 0);
    NNSi_G3dFuncSbc_NODE(rs);
    NNSi_G3dFuncSbc_POSSCALE(rs,0);
    unsigned drawn=0;
    for (unsigned i=0;i<pairs;i++) {
        rs->flag&=~NNS_G3D_RSFLAG_SKIP;
        if (!ctr_map_pair_impl(rs,4,1)) {
            NNSi_G3dFuncSbc_MAT(rs,0);
            rs->flag&=~NNS_G3D_RSFLAG_SKIP;
            NNSi_G3dFuncSbc_SHP(rs,0);
        }
        drawn+=!(rs->flag&NNS_G3D_RSFLAG_MAT_TRANSPARENT);
    }
    NNSi_G3dFuncSbc_POSSCALE(rs,0x20);
    NNSi_G3dFuncSbc_RET(rs,0);
    if (ctr_collect) {
        ++ctr_vista_models;
        ctr_vista_hits+=hit;
        ctr_vista_shapes+=drawn;
    }
    return 1;
}

static int ctr_vista_draw(NNSG3dRenderObj *obj)
{
    if (obj->anmMat) return 0;
    int hit;
    const CtrVistaScript *p=ctr_vista_plan(obj,&hit);
    if (!p) return 0;
    const NNSG3dResMdl *m=obj->resMdl;
    const NNSG3dResMat *materials=(const void *)((const u8 *)m+m->ofsMat);
    const NNSG3dResShp *shapes=(const void *)((const u8 *)m+m->ofsShp);
    /* Only the validated prefix is read. Avoid clearing all 32 slots for
     * each single-shape placement with -ftrivial-auto-var-init=zero. */
    CtrMapShape draw[CTR_VISTA_MAX] __attribute__((uninitialized));
    /* Validate the entire model before writing a single FIFO command.
     * In particular an invisible material may have no corresponding shape. */
    for (unsigned i=0;i<p->count;i++) {
        const NNSG3dResMatData *mat=NNSi_G3dGetMatDataByIdx(materials,p->pair[i].mat);
        if (!mat || mat->itemTag || (mat->flag&1)) return 0;
        u32 attr=(NNS_G3dGlb.prmPolygonAttr & ~mat->polyAttrMask) |
                 (mat->polyAttr & mat->polyAttrMask);
        if (!(attr&0x1f0000u)) return 0;
        const NNSG3dResShpData *shp=NNSi_G3dGetShpDataByIdx(shapes,p->pair[i].shape);
        if (!shp || shp->itemTag) return 0;
        u32 mask0=gMatColorMaskTable[(mat->flag>>6)&7];
        u32 mask1=gMatColorMaskTable[(mat->flag>>9)&7];
        draw[i]=(CtrMapShape){{
            (NNS_G3dGlb.prmMatColor0 & ~mask0) | (mat->diffAmb & mask0),
            (NNS_G3dGlb.prmMatColor1 & ~mask1) | (mat->specEmi & mask1),
            (mat->flag&0x20) ? attr&~0x1f0000u : attr,0x2b2a,
            mat->texImageParam,mat->texPlttBase
        },(const u8 *)shp+shp->ofsDisplayList,shp->sizeDisplayList};
    }

    if (ctr_collect) {
        ++ctr_vista_models;
        ctr_vista_hits+=hit;
        ctr_vista_shapes+=p->count;
    }
    if (p->store) {
        u32 slot=0;
        NNS_G3dGeBufferOP_N(0x13,&slot,1);
    }
    ctr_vista_scale(m->info.posScale);
    for (unsigned i=0;i<p->count;i++) {
#ifdef CTR_NATIVE_MAP
        /* The first unhandled shape must still pass through the SDK.
         * A later opaque run may resume after a cold or blended shape. */
        if (CTR_NATIVE_MAP_ACTIVE && draw[i].bytes>=256) {
            i+=ctr_map_try_run(draw+i,p->count-i);
            if (i==p->count) break;
        }
#endif
        NNS_G3dGeBufferOP_N(0x293130,draw[i].args,6);
        NNS_G3dGeSendDL(draw[i].list,draw[i].bytes);
    }
    ctr_vista_scale(m->info.invPosScale);
    return 1;
}
