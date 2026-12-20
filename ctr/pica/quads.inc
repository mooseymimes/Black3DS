#include "system/sprint.h"
#include "pica/prism_words.h"
_Static_assert(_Alignof(G3dVertex)>=4,"word-aligned GX inputs");

/* The dynamic vertex and index streams are filled from low to high
 * once per stage. A given destination is reusable only if occupied by
 * the exact same converted quad in the immediately preceding stage.
 * Rigid geometry lives at the other end of the buffer, outside the
 * active dynamic range. Deferred raw writes never acquire a tag. */
typedef struct {
    G3dVertex src[4];
    unsigned epoch,base,index,flags;
    float du,dv,shift;
} CtrSpriteQuad;
static struct {
    CtrSpriteQuad slot[64];
    PicaVertex *buffer;
    u16 *elements;
    unsigned epoch,hits,tests;
} ctr_sprint_quads;

static inline void ctr_quad_stage(PicaVertex *buffer,u16 *elements)
{
    if (++ctr_sprint_quads.epoch<2 || ctr_sprint_quads.buffer!=buffer ||
        ctr_sprint_quads.elements!=elements) {
        ctr_sprint_quads.buffer=buffer;
        ctr_sprint_quads.elements=elements;
        ctr_sprint_quads.epoch=2;
        for (unsigned i=0;i<64;++i) ctr_sprint_quads.slot[i].epoch=0;
    }
}

static void ctr_sprite_quad(const G3dVertex *src,unsigned flip,unsigned base,unsigned index,
                            float du,float dv,unsigned alpha,int stereo,float shift)
{
    CtrSpriteQuad *c=&ctr_sprint_quads.slot[(base>>2)&63];
    const unsigned flags=alpha | (flip<<8) | (stereo<<9);
    const int same=c->epoch==ctr_sprint_quads.epoch-1 && c->base==base && c->index==index;
    ++ctr_sprint_quads.tests;
    if (same && c->flags==flags && c->du==du && c->dv==dv && c->shift==shift &&
        ctr_prism_equal(c->src,src,sizeof c->src)) {
        c->epoch=ctr_sprint_quads.epoch;
        ++ctr_sprint_quads.hits;
        if (ctr_collect) ++ctr_quad_early;
        return;
    }
    PicaVertex *out=ctr_sprint_quads.buffer+base;
    u16 *dst=ctr_sprint_quads.elements+index;
    if (ctr_late.active && ctr_late.n<sizeof(ctr_late.spans)/sizeof(*ctr_late.spans)) {
        ctr_late.spans[ctr_late.n++]=(CtrLateSpan){out,du,dv,4,alpha,stereo,dst,base,shift};
        ctr_late.total+=4;
        if (ctr_collect) { ctr_late_queued+=4; ++ctr_quad_late; }
        for (unsigned k=0;k<4;k++) {
            const G3dVertex *v=src+(k^((k&2) ? flip : 0));
            memcpy(out+k,(const u8 *)v+offsetof(G3dVertex,x),sizeof(CtrRawVertex));
        }
        return;
    }
    /* The two triangles depend only on the output base. Changes to
     * animation, palette, transparency or depth leave them intact. */
    if (!same) ctr_quad_indices(dst,base,4);
    if (ctr_collect) ++ctr_quad_early;
    for (unsigned k=0;k<4;k++) {
        const G3dVertex *v=src+(k^((k&2) ? flip : 0));
        const float w=v->w*(1.f/4096);
        out[k]=(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
            ((float)v->z-(float)v->w)*(1.f/8192),w,v->s*du,1.f-v->t*dv,
            shift ? shift*w : (stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f),
            v->r,v->g,v->b,alpha};
    }
    c->epoch=ctr_sprint_quads.epoch;
    c->base=base; c->index=index; c->flags=flags;
    c->du=du; c->dv=dv; c->shift=shift;
    memcpy(c->src,src,sizeof c->src);
}

/* A sprite and its shadow alternate in GX RAM but sort into separate
 * runs. Verify each group of four consecutive corners independently,
 * in draw order. First indices with the same phase modulo four cannot
 * overlap unless identical. Use one marker per group to catch repeats. */
static unsigned ctr_quad_stream(const G3dGeom *g,unsigned i,int wide,int crop,int stereo,
    float du,float dv,unsigned alpha,float shift,PicaVertex *buffer,u16 *elements,u16 *remap,
    unsigned *nvertices,unsigned *nindices)
{
    const G3dPoly *first=&g->polys[i];
    const u32 *initial=g->idx+first->first;
    const unsigned start=initial[0],flip=initial[2]==start+3;
    const unsigned base=*nvertices;
    const int sprite=CTR_SPRINT_ACTIVE && ctr_sprint_quads.buffer==buffer &&
        ctr_sprint_quads.elements==elements && (first->teximage&0xc00f0000u)==0x400f0000u &&
        (first->attr&0xffffu)==0xc0u;
    /* Fading MCSS cells use different polygon IDs. After GX sorting,
     * the PICA draw uses just the face, depth and alpha state. Coalesce
     * adjacent cells in place without crossing any state change or
     * reordering an interleaved shadow. */
    const u32 attr_mask=sprite ? ~0x3f000000u : ~0u;
    if (shift && !sprite) return 0;
    unsigned j=i;
    do {
        const G3dPoly *p=g->polys+j;
        const u32 *ix=g->idx+p->first;
        if (p->teximage!=first->teximage || p->pltt_base!=first->pltt_base ||
            ((p->attr^first->attr)&attr_mask) || p->count-3u>1u ||
            (wide && crop!=!g->verts[ix[0]].ctr_perspective)) break;
        unsigned at=ix[0];
        if (p->count!=4 || ((at^start)&3u) || at+3>=g->n_verts ||
            ix[1]!=at+1 || ix[2]!=at+2+flip || ix[3]!=at+3-flip ||
            remap[at]>base) {
            /* Previous batches use slots <= base. Restoring zero gives
             * the general gatherer the same first-use result. */
            for (unsigned k=i;k<j;k++) remap[g->idx[g->polys[k].first]]=0;
            return 0;
        }
        remap[at]=base+1;
    } while (++j<g->n_polys);
    if (j==i) return 0;
    const unsigned count=(j-i)*4;
    PicaVertex *out=buffer+base;
    u16 *dst=elements+*nindices;
    if (sprite) {
        for (unsigned q=i;q<j;q++) {
            const G3dVertex *src=g->verts+g->idx[g->polys[q].first];
            ctr_sprite_quad(src,flip,base+4*(q-i),*nindices+6*(q-i),du,dv,alpha,stereo,shift);
        }
    } else if (ctr_late.active && ctr_late.n<sizeof(ctr_late.spans)/sizeof(*ctr_late.spans)) {
        /* The next swap can overwrite GX immediately. Only the raw seven
         * words per corner survive, stored in the regular vertex buffer.
         * Index positions are reserved now but left untouched on a drop. */
        ctr_late.spans[ctr_late.n++]=(CtrLateSpan){out,du,dv,count,alpha,stereo,dst,base,0};
        ctr_late.total+=count;
        if (ctr_collect) { ctr_late_queued+=count; ctr_quad_late+=count/4; }
        for (unsigned q=i;q<j;q++,out+=4) {
            const G3dVertex *src=g->verts+g->idx[g->polys[q].first];
            for (unsigned k=0;k<4;k++) {
                const G3dVertex *v=src+(k^((k&2) ? flip : 0));
                memcpy(out+k,(const u8 *)v+offsetof(G3dVertex,x),sizeof(CtrRawVertex));
            }
        }
    } else {
        if (ctr_collect) ctr_quad_early+=count/4;
        ctr_quad_indices(dst,base,count);
        for (unsigned q=i;q<j;q++,out+=4) {
            const G3dVertex *src=g->verts+g->idx[g->polys[q].first];
            for (unsigned k=0;k<4;k++) {
                const G3dVertex *v=src+(k^((k&2) ? flip : 0));
                out[k]=(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
                     ((float)v->z-(float)v->w)*(1.f/8192),v->w*(1.f/4096),
                     v->s*du,1.f-v->t*dv,stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f,
                     v->r,v->g,v->b,alpha};
            }
        }
    }
    *nvertices+=count;
    *nindices+=6*(j-i);
    return j;
}
