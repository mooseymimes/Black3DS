#include "system/sprint.h"
#include "pica/prism_words.h"
_Static_assert(_Alignof(G3dVertex)>=4,"word-aligned GX inputs");

/* The dynamic vertex and index streams are filled from low to high
 * once per stage. A given destination is reusable only if occupied by
 * the exact same converted quad in the immediately preceding stage.
 * Rigid geometry lives at the other end of the buffer, outside the
 * active dynamic range. Pending cells acquire a ready bit only at draw. */
static struct {
    CtrSpriteQuad slot[64];
    PicaVertex *buffer;
    u16 *elements;
    unsigned epoch,hits,tests;
    int mono,refresh_indices;
} ctr_sprint_quads;

static inline void ctr_quad_stage(PicaVertex *buffer,u16 *elements)
{
    if (++ctr_sprint_quads.epoch<2 || ctr_sprint_quads.buffer!=buffer ||
        ctr_sprint_quads.elements!=elements || ctr_sprint_quads.mono!=pica_mono_stream) {
        ctr_sprint_quads.mono=pica_mono_stream;
        ctr_sprint_quads.buffer=buffer;
        ctr_sprint_quads.elements=elements;
        ctr_sprint_quads.epoch=2;
        for (unsigned i=0;i<64;++i) ctr_sprint_quads.slot[i].epoch=0;
    }
}

/* Body animations often pan all the cells of one actor together. Keep
 * the last uploaded positions as a fixed anchor and apply one translation
 * in the vertex program. Require exact float24 grid values on both ends.
 * Verify every cell before claiming any of the previous draw's slots. */
static int ctr_move_body(const G3dGeom *g,unsigned i,unsigned count,unsigned flip,
                          unsigned base,unsigned index,float du,float dv,
                          unsigned alpha,int stereo,float shift)
{
    if (count<2 || count>64) return 0;
    const unsigned epoch=ctr_sprint_quads.epoch;
    const unsigned flags=alpha | (flip<<8) | (stereo<<9);
    const CtrSpriteQuad *first=&ctr_sprint_quads.slot[(base>>2)&63];
    if (first->epoch!=epoch-1 || !first->ready || first->base!=base) return 0;
    const G3dVertex *v=g->verts+g->idx[g->polys[i].first];
    CtrRawVertex anchor;
    memcpy(&anchor,&first->src[0].x,sizeof anchor);
    if (!ctr_motion_begin(&anchor,v,du,dv,shift)) return 0;
    const CtrMotion d=ctr_motion.delta;
    u32 range=0;
    for (unsigned q=0;q<count;q++) {
        const CtrSpriteQuad *c=&ctr_sprint_quads.slot[((base>>2)+q)&63];
        if (c->epoch!=epoch-1 || !c->ready || c->base!=base+q*4 || c->index!=index+q*6 ||
            c->flags!=flags || c->du!=du || c->dv!=dv || c->shift!=shift) return 0;
        v=g->verts+g->idx[g->polys[i+q].first];
        if (d.z|d.w|d.s|d.t) {
            for (unsigned k=0;k<4;k++) {
                memcpy(&anchor,&c->src[k].x,sizeof anchor);
                if (!ctr_motion_corner(&anchor,v+k,stereo)) return 0;
            }
            continue;
        }
        /* Keep a short inner loop for the common MCSS pan. */
        for (unsigned k=0;k<4;k++) {
            const G3dVertex *a=&c->src[k],*b=&v[k];
            if ((u32)b->x-(u32)a->x!=d.x || (u32)b->y-(u32)a->y!=d.y ||
                !ctr_prism_equal(&a->z,&b->z,5*sizeof(u32))) return 0;
            range|=((u32)a->x+65536u)|((u32)a->y+65536u)|
                   ((u32)b->x+65536u)|((u32)b->y+65536u);
        }
    }
    if (range>=131072u) return 0;
    for (unsigned q=0;q<count;q++)
        ctr_sprint_quads.slot[((base>>2)+q)&63].epoch=epoch;
    if (ctr_sprint_quads.refresh_indices)
        ctr_quad_indices(ctr_sprint_quads.elements+index,base,count*4);
    ctr_motion.active=1;
    if (base==ctr_battle_vertices.prefix) ctr_battle_vertices.prefix+=count*4;
    ctr_sprint_quads.tests+=count;
    ctr_sprint_quads.hits+=count;
    if (ctr_collect) ctr_quad_early+=count;
    return 1;
}

static void ctr_sprite_quad(const G3dVertex *src,unsigned flip,unsigned base,unsigned index,
                            float du,float dv,unsigned alpha,int stereo,float shift)
{
    CtrSpriteQuad *c=&ctr_sprint_quads.slot[(base>>2)&63];
    const unsigned flags=alpha | (flip<<8) | (stereo<<9);
    const int same=c->epoch==ctr_sprint_quads.epoch-1 && c->ready && c->base==base && c->index==index;
    ++ctr_sprint_quads.tests;
    if (same && !((c->flags^flags)&~255u) && c->du==du && c->dv==dv &&
        ctr_prism_equal(c->src,src,sizeof c->src)) {
        /* An opacity ramp or a camera-depth change leaves positions,
         * UVs, colours and indices in place. Patch only the live lanes. */
        if (c->flags!=flags || c->shift!=shift) {
            PicaVertex *out=pica_at(ctr_sprint_quads.buffer,base);
            for (unsigned k=0;k<4;k++) {
                const G3dVertex *v=src+(k^((k&2) ? flip : 0));
                if (pica_mono_stream) ((PicaMonoVertex *)out)[k].a=alpha;
                else out[k].a=alpha;
                if (!pica_mono_stream && c->shift!=shift)
                    out[k].right_x=shift ? shift*out[k].w :
                        (stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f);
            }
            c->flags=flags;
            c->shift=shift;
        } else if (base==ctr_battle_vertices.prefix) ctr_battle_vertices.prefix+=4;
        if (ctr_sprint_quads.refresh_indices)
            ctr_quad_indices(ctr_sprint_quads.elements+index,base,4);
        c->epoch=ctr_sprint_quads.epoch;
        if (ctr_battle_vertices.allow) ctr_battle_vertices.kept+=4;
        ++ctr_sprint_quads.hits;
        if (ctr_collect) ++ctr_quad_early;
        return;
    }
    PicaVertex *out=pica_at(ctr_sprint_quads.buffer,base);
    u16 *dst=ctr_sprint_quads.elements+index;
    /* A long effect may wrap the cache inside one swap. Never evict a
     * cell whose deferred span still owns the snapshot. */
    const int held=c->epoch==ctr_sprint_quads.epoch && !c->ready;
    if (ctr_late.active && ctr_late.n<sizeof(ctr_late.spans)/sizeof(*ctr_late.spans)) {
        ctr_late.spans[ctr_late.n++]=(CtrLateSpan){out,du,dv,4,alpha,stereo,dst,base,NULL,shift,
                                                   held ? NULL : c};
        ctr_late.total+=4;
        if (ctr_collect) { ctr_late_queued+=4; ++ctr_quad_late; }
        if (!held) {
            c->ready=0;
            goto remember;
        }
        for (unsigned k=0;k<4;k++) {
            const G3dVertex *v=src+(k^((k&2) ? flip : 0));
            memcpy(pica_at(out,k),(const u8 *)v+offsetof(G3dVertex,x),sizeof(CtrRawVertex));
        }
        return;
    }
    /* The two triangles depend only on the output base. Changes to
     * animation, palette, transparency or depth leave them intact. */
    if (!same || ctr_sprint_quads.refresh_indices) ctr_quad_indices(dst,base,4);
    if (ctr_collect) ++ctr_quad_early;
    for (unsigned k=0;k<4;k++) {
        const G3dVertex *v=src+(k^((k&2) ? flip : 0));
        const float w=v->w*(1.f/4096);
        pica_store(out,k,(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
            ((float)v->z-(float)v->w)*(1.f/8192),w,v->s*du,1.f-v->t*dv,
            shift ? shift*w : (stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f),
            v->r,v->g,v->b,alpha});
    }
    if (held) return;
    c->ready=1;
remember:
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
    PicaVertex *out=pica_at(buffer,base);
    u16 *dst=elements+*nindices;
    /* Also cover unlit shadows, particles and flat stage cards. Only
     * MCSS cells qualify for different polygon IDs in one draw. */
    if (sprite || (ctr_battle_vertices.allow && CTR_SPRINT_ACTIVE && count<=256 &&
        ctr_sprint_quads.buffer==buffer && ctr_sprint_quads.elements==elements)) {
        if (wide && ctr_motion.allow &&
            ctr_move_body(g,i,j-i,flip,base,*nindices,du,dv,alpha,stereo,shift)) {
            *nvertices+=count;
            *nindices+=6*(j-i);
            return j;
        }
        for (unsigned q=i;q<j;q++) {
            const G3dVertex *src=g->verts+g->idx[g->polys[q].first];
            ctr_sprite_quad(src,flip,base+4*(q-i),*nindices+6*(q-i),du,dv,alpha,stereo,shift);
        }
    } else if (ctr_late.active && ctr_late.n<sizeof(ctr_late.spans)/sizeof(*ctr_late.spans)) {
        /* The next swap can overwrite GX immediately. Only the raw seven
         * words per corner survive, stored in the regular vertex buffer.
         * Index positions are reserved now but left untouched on a drop. */
        ctr_late.spans[ctr_late.n++]=(CtrLateSpan){out,du,dv,count,alpha,stereo,dst,base,NULL,0,NULL};
        ctr_late.total+=count;
        if (ctr_collect) { ctr_late_queued+=count; ctr_quad_late+=count/4; }
        for (unsigned q=i;q<j;q++,out=pica_at(out,4)) {
            const G3dVertex *src=g->verts+g->idx[g->polys[q].first];
            for (unsigned k=0;k<4;k++) {
                const G3dVertex *v=src+(k^((k&2) ? flip : 0));
                memcpy(pica_at(out,k),(const u8 *)v+offsetof(G3dVertex,x),sizeof(CtrRawVertex));
            }
        }
    } else {
        if (ctr_collect) ctr_quad_early+=count/4;
        ctr_quad_indices(dst,base,count);
        for (unsigned q=i;q<j;q++,out=pica_at(out,4)) {
            const G3dVertex *src=g->verts+g->idx[g->polys[q].first];
            for (unsigned k=0;k<4;k++) {
                const G3dVertex *v=src+(k^((k&2) ? flip : 0));
                pica_store(out,k,(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
                     ((float)v->z-(float)v->w)*(1.f/8192),v->w*(1.f/4096),
                     v->s*du,1.f-v->t*dv,stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f,
                     v->r,v->g,v->b,alpha});
            }
        }
    }
    *nvertices+=count;
    *nindices+=6*(j-i);
    return j;
}
