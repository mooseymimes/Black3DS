/* The background and effects use short indexed strips between the
 * resident floor and the sprite cells. Retain only their live GX words,
 * in output order. Sorting and remapping still run on every swap.
 * Output slots are allocated monotonically, so no previous write this
 * swap can have touched a matching span. Never trust a skipped raw copy
 * as a converted vertex, even when the next pose is byte-identical. */
/* Compare the 7 aligned GX words in place. These are short, strided
 * records, so a block prefetch or a call per corner is unnecessary. */
static inline int ctr_same_corner(const CtrRawVertex *a,const G3dVertex *b)
{
    u32 rgb,old;
    memcpy(&rgb,&b->r,4);
    memcpy(&old,&a->r,4);
    return a->x==b->x && a->y==b->y && a->z==b->z && a->w==b->w &&
           a->s==b->s && a->t==b->t && old==rgb;
}

#include "pica/motion.inc"
struct CtrBattleSpan {
    unsigned frame,base,count,alpha;
    float du,dv;
    int stereo,ready;
};
enum { BATTLE_POINTS=256, BATTLE_RUNS=24 };
static struct {
    CtrRawVertex point[BATTLE_POINTS];
    CtrBattleSpan run[BATTLE_RUNS];
    PicaVertex *buffer;
    unsigned frame,n,kept,deferred,prefix;
    int mono,allow;
} ctr_battle_vertices;

static void ctr_battle_vertices_begin(int battle,PicaVertex *buffer)
{
    if (++ctr_battle_vertices.frame<2 || ctr_battle_vertices.mono!=pica_mono_stream ||
        ctr_battle_vertices.buffer!=buffer) {
        memset(ctr_battle_vertices.run,0,sizeof ctr_battle_vertices.run);
        ctr_battle_vertices.frame=2;
        ctr_battle_vertices.mono=pica_mono_stream;
        ctr_battle_vertices.buffer=buffer;
    }
    ctr_battle_vertices.n=ctr_battle_vertices.kept=ctr_battle_vertices.deferred=0;
    ctr_battle_vertices.prefix=0;
    ctr_battle_vertices.allow=battle;
}

static int ctr_battle_strip(unsigned base,const G3dVertex *v,const u16 *order,
                             unsigned count,float du,float dv,unsigned alpha,int stereo,int whole)
{
    if (count<4 || base+count>BATTLE_POINTS || ctr_battle_vertices.n==BATTLE_RUNS) return 0;
    CtrBattleSpan *s=&ctr_battle_vertices.run[ctr_battle_vertices.n++];
    CtrRawVertex *raw=ctr_battle_vertices.point+base;
    const unsigned frame=ctr_battle_vertices.frame;
    unsigned i=0;
    if (s->frame==frame-1 && s->base==base && s->count==count && s->ready &&
        s->du==du && s->dv==dv && s->alpha==alpha && s->stereo==stereo) {
        while (i<count && ctr_same_corner(raw+i,v+order[i])) ++i;
        if (!i && whole && count>=8 && ctr_motion.allow &&
            ctr_motion_begin(raw,v+order[0],du,dv,0)) {
            unsigned j=0;
            while (j<count && ctr_motion_corner(raw+j,v+order[j],stereo)) ++j;
            if (j==count) {
                ctr_motion.active=1;
                i=count;
            }
        }
        if (i==count) {
            s->frame=frame;
            ctr_battle_vertices.kept+=count;
            if (base==ctr_battle_vertices.prefix) ctr_battle_vertices.prefix+=count;
            return 1;
        }
    }
    /* Preserve the equal prefix. A dropped swap may replace every input
     * before the next display, so deferred conversion owns all its bytes. */
    for (;i<count;i++) memcpy(raw+i,&v[order[i]].x,sizeof *raw);
    *s=(CtrBattleSpan){frame,base,count,alpha,du,dv,stereo,1};
    if (!ctr_late.active || ctr_late.n>=sizeof ctr_late.spans/sizeof *ctr_late.spans) return 0;
    s->ready=0;
    ctr_late.spans[ctr_late.n++]=(CtrLateSpan){
        .dest=pica_at(ctr_battle_vertices.buffer,base),.du=du,.dv=dv,.count=count,
        .alpha=alpha,.stereo=stereo,.retained=s};
    ctr_late.total+=count;
    ctr_battle_vertices.deferred+=count;
    if (ctr_collect) ctr_late_queued+=count;
    return 1;
}
