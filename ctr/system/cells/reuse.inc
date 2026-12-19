/* A cell uses slot 29 for its body and 30 for its shadow. Compare the
 * actual input matrices and pose, never an actor pointer or frame number.
 * Keep palette, texture coordinates, opacity and vertex colour live. */
#include "system/sprint.h"
#include "pica/prism_words.h"
#include <stddef.h>
typedef struct {
    unsigned char pose[offsetof(CtrCellDraw,depth)];
    unsigned valid,view,flip,vector;
    fx32 depth, corners[4][4];
    G3dMtx base,direction,projection;
    G3dMtx pos,vec,clip;
} CtrCellShape;
_Static_assert(offsetof(CtrCellDraw,depth)%4==0 && sizeof(G3dMtx)%4==0 &&
               _Alignof(CtrCellShape)>=4 && _Alignof(CtrCellDraw)>=4 &&
               _Alignof(G3dMtx)>=4,"word-aligned MCSS inputs");

static unsigned ctr_shape_hits,ctr_shape_tests;
void ctr_sprint_stats(unsigned *hits,unsigned *tests,unsigned *quads,unsigned *draws)
{
    *hits=ctr_shape_hits; *tests=ctr_shape_tests;
    ctr_shape_hits=ctr_shape_tests=0;
#ifdef CTR_QUAD_STREAM
    *quads=ctr_sprint_quads.hits; *draws=ctr_sprint_quads.tests;
    ctr_sprint_quads.hits=ctr_sprint_quads.tests=0;
#else
    *quads=*draws=0;
#endif
}

static const fx32 (*ctr_cell_corners(G3dGx *gx,const CtrCellDraw *p,int shadow,
                                     fx32 fresh[4][4]))[4]
{
    G3dMtxStack *st=&gx->mtx;
    const unsigned slot=shadow ? 30 : 29;
    const unsigned flip=!shadow && p->flip;
    const fx32 depth=shadow ? 0 : (fx32)p->depth;
    const unsigned vector=shadow || !p->shadow;
    CtrCellShape *entry=NULL;
    if (CTR_SPRINT_ACTIVE) {
        /* The order in GX memory is stable while the camera and animation
         * are stationary. A change to the order can only cause a miss. */
        static CtrCellShape shapes[64];
        entry=&shapes[(gx->out->n_verts>>2)&63u];
        ++ctr_shape_tests;
        if (entry->valid && entry->depth==depth && entry->flip==flip && entry->vector==vector &&
            ctr_prism_equal(entry->pose,p,sizeof entry->pose) &&
            ctr_prism_equal(&entry->base,&st->pos_stack[slot],sizeof entry->base) &&
            ctr_prism_equal(&entry->projection,&st->proj,sizeof entry->projection) &&
            (!vector || ctr_prism_equal(&entry->direction,&st->vec_stack[slot],sizeof entry->direction)) &&
            entry->view==g3d_mtx_view_scale_generation()) {
            ++ctr_shape_hits;
            /* For a body followed by a shadow, the next restore replaces
             * the entire transform before any matrix read is possible. */
            if (vector) {
                st->pos=entry->pos;
                st->vec=entry->vec;
                st->clip=entry->clip;
                st->view_gen=entry->view;
                st->clip_dirty=0;
            }
            return entry->corners;
        }
    }
    ctr_cell_matrix(st->pos.m,st->pos_stack[slot].m,p,flip,depth,0);
    if (vector) ctr_cell_matrix(st->vec.m,st->vec_stack[slot].m,p,flip,depth,1);
    st->clip_dirty=1;
    const fx32 *c=g3d_mtx_stack_clip(st)->m;
    fx32 (*clip)[4]=fresh;
    if (entry) {
        entry->valid=1; entry->view=st->view_gen;
        entry->flip=flip; entry->depth=depth; entry->vector=vector;
        memcpy(entry->pose,p,sizeof entry->pose);
        entry->base=st->pos_stack[slot];
        entry->projection=st->proj;
        if (vector) {
            entry->direction=st->vec_stack[slot];
            entry->pos=st->pos; entry->vec=st->vec; entry->clip=st->clip;
        }
        clip=entry->corners;
    }
    /* The local vertices are (0,0), (0,-256), (256,-256), (256,0).
     * Subtract in 64 bits before the shift, including at negative edges. */
    for (unsigned k=0;k<4;++k) {
        const fx32 t=c[12+k];
        clip[0][k]=t;
        clip[1][k]=t+(fx32)(-(s64)c[4+k]>>4);
        clip[2][k]=t+(fx32)(((s64)c[k]-c[4+k])>>4);
        clip[3][k]=t+(c[k]>>4);
    }
    return clip;
}
