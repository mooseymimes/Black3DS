#include "system/crest.h"

/* NNS_G3dGeSendDL splits a sub-256-byte list at its first word. The
 * ordinary packet decoder therefore consumes its BEGIN, UV, NORMAL and
 * first vertex before the complete-list cache gets to see the transfer.
 * Keep these tiny lists separate so they cannot evict a town's large
 * shapes or invalidate any retained scenery, skin or PICA spans. */
static CtrMesh *ctr_short_lookup(u32 cmd,const u32 *args,u32 words)
{
    static CtrMesh *bucket[64];
    static u32 arena[24*1024/4],used;
    u32 hash=(args[3]^args[words/2]^args[words-2]^words)*0x9e3779b9u>>26;
    for (CtrMesh *m=bucket[hash];m;m=m->next) {
        const u32 *key=(const u32 *)(m->points+m->count);
        if (m->words==words+1 && *key==cmd && ctr_words_equal(key+1,args,words)) return m;
    }
    /* The arena owns every byte and no reference survives a draw. Keep
     * room for one bounded decode. An unsupported list commits nothing. */
    const u32 fixed=sizeof(CtrMesh)+sizeof(CtrLighting)+(words+1)*4;
    if (used+fixed+words*sizeof(CtrPoint)>sizeof arena) {
        memset(bucket,0,sizeof bucket);
        used=0;
    }
    CtrMesh *m=(CtrMesh *)(arena+used/4);
    u32 full[63];
    full[0]=cmd;
    memcpy(full+1,args,words*4);
    if (ctr_mesh_decode(m,full,words+1,words)!=1 || m->slots ||
        !(m->points[0].flags&CTR_MESH_NORMAL)) return NULL;
    u32 *key=(u32 *)(m->points+m->count);
    memcpy(key,full,(words+1)*4);
    m->lighting=(CtrLighting *)(key+words+1);
    memset(m->lighting,0,sizeof *m->lighting);
    used+=fixed+m->count*sizeof(CtrPoint);
    m->next=bucket[hash];
    bucket[hash]=m;
    return m;
}

static int ctr_short_shape(u32 cmd,const u32 *args,u32 words)
{
    G3dGx *gx=&g_hw.gx;
    const u32 mask=G3D_ATTR_LIGHTS(gx->poly_attr_pending);
    if (!mask || words<11 || words>62 || gx->batch_open ||
        gx->out!=&g_hw.geom || g_hw.viewport!=FULL_VIEWPORT) return 0;
    CtrMesh *m=ctr_short_lookup(cmd,args,words);
    if (!m || m->count>gx->out->cap_verts-gx->out->n_verts) return 0;
    const u32 commands=gx->commands;
    ctr_lit_colors(m,gx,mask);
    ctr_mesh_transform(gx,m,0);
    /* The accepted headers always establish UV, normal and colour
     * before any positions. Leave precisely the final vertex registers
     * and the cursor of the split header for subsequent commands. */
    const CtrPoint *p=m->points+m->count-1;
    g3d_gx_exec(gx,0x21,&p->normal);
    gx->cx=p->x; gx->cy=p->y; gx->cz=p->z;
    gx->cs=p->s; gx->ct=p->t;
    gx->cr=p->r; gx->cg=p->g; gx->cb=p->b;
    gx->commands=commands+m->commands;
    for (unsigned j=0;j<6;++j) gx->vtx_cmd_count[j]+=m->op_count[j];
    g_hw.vtx_adjusted=gx->out->n_verts;
    const u32 last=cmd==0x23212240u ? 2 : 1;
    ctr_map_consumed(cmd,last,last);
    publish_stat();
    publish_ram_count();
    return 1;
}
