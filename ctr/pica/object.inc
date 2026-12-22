/* Resident scenery, continued from object_state.inc. */
static void object_init(void)
{
    object.flag=shaderInstanceGetUniformLocation(shader.vertexShader,"scenic");
    if (object.flag<0x68 || object.flag>=0x78) return;
    C3D_BoolUnifSet(GPU_VERTEX_SHADER,object.flag,false);
    if (!skin.ready || !C3Di_RenderQueueWaitDone || !access("oldscenery",R_OK)) {
        pica_object_mode=0;
        ctr_title_fast=ctr_rooms=ctr_effects=0;
        if (!skin.ready || !C3Di_RenderQueueWaitDone) return;
    }
    object.data=linearAlloc(OBJECT_BYTES);
    if (!object.data) return;
    object.regular=*C3D_GetAttrInfo();
    object.regular_buffers=*C3D_GetBufInfo();
    C3D_AttrInfo *a=&object.attributes;
    AttrInfo_Init(a);
    if (AttrInfo_AddLoader(a,0,GPU_SHORT,4)<0 || AttrInfo_AddLoader(a,1,GPU_SHORT,2)<0 ||
        AttrInfo_AddLoader(a,2,GPU_UNSIGNED_BYTE,4)<0) return;
    BufInfo_Init(&object.buffers);
    if (BufInfo_Add(&object.buffers,object.data,sizeof(PicaObjectVertex),3,0x210)<0) return;
    object.bottom=OBJECT_BYTES;
    object.ready=1;
}

int pica_object_ready(void) { return object.ready && gpu_status>0 && !object.pause; }

/* Called once per staged swap, before any list asks for space. */
void pica_object_begin(void)
{
    object.draws=0;
    if (object.pause) --object.pause;
    if (object.wipes) --object.wipes;
    if (!object.full) return;
    C3Di_RenderQueueWaitDone();
    object.full=0;
    object.top=object.keys=0;
    object.bottom=OBJECT_BYTES;
    memset(object.mesh,0,sizeof object.mesh);
    if (ctr_collect) ++ctr_object_stats.wiped;
    /* Two refills within a few seconds: this area does not fit. */
    if (object.wipes) object.pause=600;
    object.wipes=150;
}

void pica_object_cancel(void) { object.draws=0; }

int pica_object_mesh(const void *mesh,unsigned arena,unsigned colors,unsigned vertices,unsigned indices,
                     PicaObjectVertex **v,unsigned short **e,unsigned *base)
{
    *v=NULL;
    if (!object.ready || object.full) return -1;
    unsigned k=((u32)(uintptr_t)mesh*0x9e3779b9u)>>24;
    for (;object.mesh[k].mesh;k=(k+1)&(OBJECT_KEYS-1))
        if (object.mesh[k].mesh==mesh && object.mesh[k].arena==arena && object.mesh[k].colors==colors)
            return k;
    const unsigned need=vertices*sizeof(PicaObjectVertex);
    const unsigned low=(object.bottom-indices*sizeof(u16))&~31u;
    if (object.keys>=OBJECT_KEYS*3/4 || indices*sizeof(u16)>object.bottom || object.top+need>low) {
        object.full=1;
        return -1;
    }
    object.mesh[k]=(ObjectMesh){mesh,arena,colors,vertices,object.top,low,indices};
    *v=(PicaObjectVertex *)(object.data+object.top);
    *e=(u16 *)(object.data+low);
    *base=object.top/sizeof(PicaObjectVertex);
    object.top=(object.top+need+31u)&~31u;
    object.bottom=low;
    ++object.keys;
    return k;
}

void pica_object_flush(int slot)
{
    const ObjectMesh *m=object.mesh+slot;
    GSPGPU_FlushDataCache(object.data+m->count,(m->vertices*sizeof(PicaObjectVertex)+31u)&~31u);
    GSPGPU_FlushDataCache(object.data+m->first,(m->indices*sizeof(u16)+31u)&~31u);
}

int pica_object_batch(int slot,const unsigned char *rgba,unsigned tw,unsigned th,unsigned long long hash,
                      unsigned wrap,unsigned attr,const float *row)
{
    if (slot<0 || object.draws==OBJECT_DRAWS) return 0;
    C3D_Tex *tex=rgba ? pica_texture(rgba,tw,th,hash,0) : NULL;
    if (rgba && !tex) return 0;
    const ObjectMesh *m=object.mesh+slot;
    ObjectDraw *d=object.draw+object.draws++;
    d->tex=tex; d->attr=attr; d->wrap=wrap;
    d->first=m->first; d->count=m->indices;
    for (unsigned k=0;k<OBJECT_ROWS;++k,row+=4) d->row[k]=FVec4_New(row[0],row[1],row[2],row[3]);
    return 1;
}

/* The first draws of a view. The caller sets the viewport, eye and limits
 * and starts every other piece of state from scratch afterwards. */
static void object_draw(void)
{
    if (!object.draws) return;
    const int stereo=scene.height==384;
    C3D_SetAttrInfo(&object.attributes);
    C3D_SetBufInfo(&object.buffers);
    C3D_BoolUnifSet(GPU_VERTEX_SHADER,object.flag,true);
    if (stereo) C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.wide,true);
    C3D_SetScissor(GPU_SCISSOR_DISABLE,0,0,0,0);
    C3D_DepthTest(true,GPU_GREATER,GPU_WRITE_ALL);
    int textured=-1,faces=-1,wrap=-1;
    C3D_Tex *last=NULL;
    for (unsigned i=0;i<object.draws;++i) {
        const ObjectDraw *d=object.draw+i;
        if (C3D_GetCmdBufUsage()>0.95f) C3D_FrameSplit(GX_CMDLIST_FLUSH);
        if (textured!=!!d->tex) {
            textured=!!d->tex;
            C3D_TexEnv *env=C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            C3D_TexEnvSrc(env,C3D_Both,textured ? GPU_TEXTURE0 : GPU_PRIMARY_COLOR,
                          textured ? GPU_PRIMARY_COLOR : 0,0);
            C3D_TexEnvFunc(env,C3D_Both,textured ? GPU_MODULATE : GPU_REPLACE);
        }
        const int cull=(d->attr>>6)&3;
        if (faces!=cull) {
            faces=cull;
            C3D_CullFace(cull==3 ? GPU_CULL_NONE : cull==2 ? GPU_CULL_BACK_CCW : GPU_CULL_FRONT_CCW);
        }
        if (d->tex && (d->tex!=last || wrap!=d->wrap)) {
            last=d->tex; wrap=d->wrap;
            C3D_TexSetWrap(last,pica_wrap(wrap),pica_wrap(wrap>>1));
            C3D_TexBind(0,last);
        }
        memcpy(C3D_FVUnifWritePtr(GPU_VERTEX_SHADER,skin.pose,OBJECT_ROWS),d->row,sizeof d->row);
        C3D_DrawElements(GPU_TRIANGLES,d->count,C3D_UNSIGNED_SHORT,object.data+d->first);
    }
    if (stereo) C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.wide,false);
    C3D_BoolUnifSet(GPU_VERTEX_SHADER,object.flag,false);
    C3D_SetAttrInfo(&object.regular);
    C3D_SetBufInfo(&object.regular_buffers);
}

static void object_textures(void)
{
    for (unsigned i=0;i<object.draws && ctr_raw_count;++i)
        if (object.draw[i].tex) ctr_finish_raw(object.draw[i].tex);
}
