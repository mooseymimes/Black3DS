/* Keep the exact push, scale, attribute, begin, end, box and pop order.
 * The wait runs before POP, as in the SDK. The normal NNS sender owns
 * buffering and busy-list handling. Do not merge across a pending packet. */
static inline int ctr_block_finish_test(void)
{
    int result=1;
    NNS_G3dGeFlushBuffer();
    while (G3X_GetBoxTestResult(&result)!=0) {}
    u32 one=1;
    NNS_G3dGeBufferOP_N(0x12,&one,1);
    return result!=0;
}

static int ctr_block_model_test(FieldG3dMapModel *model)
{
    const FieldG3dMapModelInfo *info=&model->info;
    const u32 scale=info->boxPosScale;
    const u32 packet[]={scale,scale,scale,0x30c1,0,0x7041,
        (u16)info->boxX|((u32)(u16)info->boxY<<16),
        (u16)info->boxZ|((u32)(u16)info->boxW<<16),
        (u16)info->boxH|((u32)(u16)info->boxD<<16)};
    NNS_G3dGeBufferOP_N(0x40291b11u,packet,9);
    return ctr_block_finish_test();
}

/* LOAD43, MULT43, PUSH, SCALE, then POLYGON_ATTR, BEGIN, END, BOX_TEST.
 * The original matrices are copied bit for bit. In particular do not
 * pre-multiply them using a different rounding rule on ARM. */
static int ctr_block_placed_test(FieldG3dMapModel *model,const void *base,const void *place)
{
    const FieldG3dMapModelInfo *info=&model->info;
    u32 pkt[33];
    __builtin_memcpy(pkt,base,48);
    __builtin_memcpy(pkt+12,place,48);
    pkt[24]=pkt[25]=pkt[26]=info->boxPosScale;
    pkt[27]=0x70414029;
    pkt[28]=0x30c1;
    pkt[29]=0;
    pkt[30]=(u16)info->boxX|((u32)(u16)info->boxY<<16);
    pkt[31]=(u16)info->boxZ|((u32)(u16)info->boxW<<16);
    pkt[32]=(u16)info->boxH|((u32)(u16)info->boxD<<16);
    NNS_G3dGeBufferOP_N(0x1b111917u,pkt,33);
    return ctr_block_finish_test();
}
