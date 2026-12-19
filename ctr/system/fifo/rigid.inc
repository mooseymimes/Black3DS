#include "system/summit.h"
#include "system/prism.h"
static unsigned ctr_prism_idx_hits,ctr_prism_idx_tests;
void ctr_prism_geom_stats(unsigned *hits,unsigned *tests)
{
    *hits=ctr_prism_idx_hits; *tests=ctr_prism_idx_tests;
    ctr_prism_idx_hits=ctr_prism_idx_tests=0;
}
/* Large opaque GX lists keep an indexed copy at the end of the existing
 * vertex allocation. A moving camera only needs four clip-space deltas.
 * Indices still come from the live, culled and depth-sorted polygons. */
enum { CTR_RIGID_BASE=PICA_CORNERS-6144, CTR_RIGID_SPANS=32 };
enum { CTR_SLOT_EMPTY, CTR_SLOT_MOVABLE, CTR_SLOT_PROBE, CTR_SLOT_FIXED };
/* TEXCOORD computes floor((s*A + t*B + C + D)/4096). Only the
 * integral portion of C+D may move after upload. Preserve the live
 * fractional bits in the key so rounding cannot change at a seam. */
typedef struct {
    fx32 shape[6];
    s32 origin[2];
} CtrUvPose;

static CtrUvPose ctr_rigid_uv(const fx32 *u)
{
    if (!u) return (CtrUvPose){.shape={4096,0,0,4096,0,0}};
    const s64 a=(s64)u[8]+u[12], b=(s64)u[9]+u[13];
    return (CtrUvPose){.shape={u[0],u[1],u[4],u[5],a&4095,b&4095},
                       .origin={a>>12,b>>12}};
}
typedef struct {
    const CtrMesh *mesh;
    u32 slot, generation;
    fx32 anchor[4], min_w;
    float du,dv;
    int stereo,ready;
    CtrUvPose uv;
} CtrResident;
typedef struct {
    const CtrMesh *mesh;
    u32 first,slot,generation;
    fx32 shift[4];
    int bound;
#ifdef CTR_ATLAS
    CtrScenery *block;
#endif
    CtrUvPose uv;
} CtrRigidSpan;
static struct {
    CtrRigidSpan span[CTR_RIGID_SPANS];
    CtrRigidSpan extra[CTR_RIGID_SPANS];
    CtrResident gpu[CTR_RIGID_SPANS];
    unsigned n,next,valid,draws,candidates,primary;
} ctr_rigid;

static void ctr_rigid_reset(void)
{
    ctr_rigid.n=0;
    ctr_rigid.candidates=0;
    ctr_rigid.next=CTR_RIGID_BASE;
}

static void ctr_rigid_invalidate(void)
{
#ifdef CTR_SCENERY
    /* A decoder arena recycle can occur in the middle of a frame. */
    ctr_scenery_restore();
    ctr_scenery_finish(0);
#endif
    ctr_rigid_reset();
    ctr_rigid.valid=0;
}

#ifdef CTR_ATLAS
static CtrScenery *ctr_atlas_block(const CtrMesh *m,u32 first)
{
    if (!ctr_scenery.n || !CTR_ATLAS_ENABLED) return NULL;
    CtrScenery *b=ctr_scenery.span+ctr_scenery.n-1;
    return b->base==first && b->mesh==m ? b : NULL;
}
#endif

static void ctr_rigid_record(const CtrMesh *m,u32 first,const fx32 *shift)
{
    if (ctr_rigid.n==CTR_RIGID_SPANS || ctr_rigid.next<CTR_RIGID_BASE ||
        m->count>PICA_CORNERS-ctr_rigid.next) return;
    CtrRigidSpan *s=&ctr_rigid.span[ctr_rigid.n++];
    *s=(CtrRigidSpan){.mesh=m,.first=first,.slot=ctr_rigid.next,
                      .generation=m->lighting->generation,.uv=ctr_rigid_uv(NULL)};
    memcpy(s->shift,shift,sizeof s->shift);
#ifdef CTR_ATLAS
    s->block=ctr_atlas_block(m,first);
#endif
    ctr_rigid.next+=m->count;
}

/* Large static lists keep their original slots and priority. Smaller
 * scenery and scrolling lists use the tail space left at the swap. */
static void ctr_rigid_candidate(const CtrMesh *m,u32 first,const fx32 *shift,const fx32 *uv)
{
    if (ctr_rigid.candidates==CTR_RIGID_SPANS) return;
    CtrRigidSpan *s=ctr_rigid.extra+ctr_rigid.candidates++;
    *s=(CtrRigidSpan){.mesh=m,.first=first,.generation=m->lighting->generation,
                      .uv=ctr_rigid_uv(uv)};
    memcpy(s->shift,shift,sizeof s->shift);
#ifdef CTR_ATLAS
    s->block=ctr_atlas_block(m,first);
#endif
}

static int ctr_rigid_begin(unsigned polys)
{
    /* Even if every polygon falls back, the dynamic stream must fit
     * below the reserved tail. Deferred captures have a separate layout. */
    if (polys>CTR_RIGID_BASE/4 || ctr_skin.n) {
        ctr_rigid.valid=0;
        return 0;
    }
    if ((!ctr_rigid.n && !ctr_rigid.candidates) || !pica_rigid_available()) return 0;
    ctr_rigid.primary=ctr_rigid.n;
    for (unsigned j=0;j<ctr_rigid.candidates && ctr_rigid.n<CTR_RIGID_SPANS;++j) {
        CtrRigidSpan *x=ctr_rigid.extra+j;
        if (x->mesh->count>PICA_CORNERS-ctr_rigid.next) continue;
        x->slot=ctr_rigid.next;
        ctr_rigid.span[ctr_rigid.n++]=*x;
        ctr_rigid.next+=x->mesh->count;
    }
    ctr_rigid.candidates=0;
    if (!ctr_rigid.n) return 0;
    ctr_rigid.draws=0;
    for (unsigned i=0;i<ctr_rigid.n;++i) {
        CtrRigidSpan *s=ctr_rigid.span+i;
        CtrResident *r=ctr_rigid.gpu+i;
        s->bound=0;
        /* A new layout invalidates the entire following suffix, including
         * hidden objects whose previous allocations may now overlap. */
        if (i>=ctr_rigid.valid || s->mesh!=r->mesh || s->slot!=r->slot) {
            *r=(CtrResident){.mesh=s->mesh,.slot=s->slot};
            ctr_rigid.valid=i+1;
        }
    }
    return 1;
}

/* Outdoor maps can exceed the translation guard while the camera is
 * stationary. After observing the exact same pose twice, upload these
 * vertices with the ordinary gatherer's arithmetic. No delta is applied
 * by the GPU, even to scrolling UVs. Full-width Z and W must be converted
 * separately before subtraction, and each corner owns its stereo bit. */
static void __attribute__((noinline)) ctr_fixed_upload(PicaVertex *out,
        const G3dVertex *v,u32 count,float du,float dv,int stereo)
{
    for (u32 n=0;n<count;++n,++v,++out)
        *out=(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
            ((float)v->z-(float)v->w)*(1.f/8192),v->w*(1.f/4096),
            v->s*du,1.f-v->t*dv,stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f,
            v->r,v->g,v->b,31};
}

static int ctr_rigid_stage(const G3dGeom *g,u32 *at,PicaVertex *buffer,
                           u16 *elements,unsigned *end,float du,float dv,
                           int stereo,float *move)
{
    if (ctr_rigid.draws>=48) return 0;
    const G3dPoly *p=g->polys+*at;
    const u32 first=g->idx[p->first];
    unsigned i=0;
    while (i<ctr_rigid.n && first-ctr_rigid.span[i].first>=ctr_rigid.span[i].mesh->count)
        ++i;
    if (i==ctr_rigid.n) return 0;
    CtrRigidSpan *s=ctr_rigid.span+i;
    CtrResident *r=ctr_rigid.gpu+i;
    const CtrMesh *m=s->mesh;
    if (m->lighting->generation!=s->generation || !m->lighting->offsets) return 0;
    const int ds=s->uv.origin[0]-r->uv.origin[0];
    const int dt=s->uv.origin[1]-r->uv.origin[1];
    int hit=r->ready && r->generation==s->generation &&
                  r->du==du && r->dv==dv && r->stereo==stereo &&
                  !memcmp(r->uv.shape,s->uv.shape,sizeof s->uv.shape) &&
                  ds>=-16384 && ds<=16384 && dt>=-16384 && dt<=16384;
    if (CTR_SUMMIT_ACTIVE && r->ready>=CTR_SLOT_PROBE) {
        if (hit && !ds && !dt && !memcmp(r->anchor,s->shift,sizeof r->anchor)) {
            hit=r->ready==CTR_SLOT_FIXED;
            if (!hit) {
                if (s->bound) return 0;
                ctr_fixed_upload(buffer+s->slot,g->verts+s->first,m->count,du,dv,stereo);
                pica_rigid_flush(s->slot,m->count);
                r->ready=CTR_SLOT_FIXED;
            }
            for (unsigned k=0;k<6;k++) move[k]=0;
            goto indices;
        }
        hit=0;
    }
    if (!hit) {
        /* Never overwrite vertices already referenced by a queued draw. */
        if (s->bound) return 0;
        r->ready=CTR_SLOT_EMPTY;
        memcpy(r->anchor,s->shift,sizeof r->anchor);
        r->du=du; r->dv=dv; r->stereo=stereo;
        r->uv=s->uv;
        r->generation=s->generation;
        r->min_w=0x7fffffff;
        const G3dVertex *v=g->verts+s->first;
        PicaVertex *out=buffer+s->slot;
        for (u32 n=0;n<m->count;++n,++v,++out) {
            if ((u32)v->x+0x200000u>=0x400000u || (u32)v->y+0x200000u>=0x400000u ||
                (u32)v->z+0x200000u>=0x400000u || (u32)v->w+0x200000u>=0x400000u ||
                (u32)v->s+32768u>65535u || (u32)v->t+32768u>65535u) {
                if (CTR_SUMMIT_ACTIVE) r->ready=CTR_SLOT_PROBE;
                return 0;
            }
            if (v->w<r->min_w) r->min_w=v->w;
            *out=(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
                (v->z-v->w)*(1.f/8192),v->w*(1.f/4096),
                v->s*du,1.f-v->t*dv,stereo ? 1.f : 0.f,v->r,v->g,v->b,31};
        }
        pica_rigid_flush(s->slot,m->count);
        r->ready=CTR_SLOT_MOVABLE;
    }
    /* Use the first camera position as origin to avoid subtracting
     * distant world coordinates at the GPU's limited precision. */
    for (unsigned k=0;k<4;++k) {
        const s64 d=(s64)s->shift[k]-r->anchor[k];
        if (d < -0x200000 || d > 0x200000) return 0;
        move[k]=(float)d*(1.f/4096);
    }
    if (stereo && r->min_w*(1.f/4096)+move[3]<=0) return 0;
    move[2]=(move[2]-move[3])*0.5f;
    move[4]=hit && ds ? ds*du : 0.f;
    move[5]=hit && dt ? -dt*dv : 0.f;
indices: ;
    unsigned j=*at,e=*end;
#ifdef CTR_ATLAS
    /* The sorter stably partitions opaque runs. A preceding translucent
     * draw can move this entire run earlier, but never inside another
     * opaque run. Identify its actual start by the first visible GX index. */
    CtrScenery *b=s->block;
    int eligible=b && b->draw && b->visible && b->first+b->polys<=PICA_POLYS &&
        p->first==b->idx+(b->draw==2 ? 0 : ctr_atlas_faces[b->first]>>1) &&
        b->visible<=g->n_polys-j;
    if (eligible && b->slot==s->slot && b->triangles) {
        memcpy(elements+e,ctr_atlas_elements+6*b->first,b->triangles*sizeof(u16));
        j+=b->visible;
        e+=b->triangles;
        if (ctr_collect) {
            if (b->draw==2) ctr_prism_idx_hits+=b->triangles;
            else ctr_atlas_copied+=b->triangles;
        }
    } else
#endif
    {
    for (;j<g->n_polys;++j) {
        const G3dPoly *q=g->polys+j;
        if (q->teximage!=p->teximage || q->pltt_base!=p->pltt_base ||
            q->attr!=p->attr || q->count-3u>1u) break;
        const u32 *src=g->idx+q->first;
        const u32 a=src[0]-s->first,b=src[1]-s->first,c=src[2]-s->first;
        if (a>=m->count || b>=m->count || c>=m->count ||
            (q->count==4 && src[3]-s->first>=m->count)) break;
        elements[e++]=s->slot+a; elements[e++]=s->slot+b; elements[e++]=s->slot+c;
        if (q->count==4) {
            elements[e++]=s->slot+a; elements[e++]=s->slot+c;
            elements[e++]=s->slot+src[3]-s->first;
        }
    }
    if (j==*at) return 0;
#ifdef CTR_ATLAS
    if (eligible && j-*at==b->visible) {
        b->slot=s->slot;
        b->triangles=e-*end;
        memcpy(ctr_atlas_elements+6*b->first,elements+*end,b->triangles*sizeof(u16));
    }
#endif
    }
#ifdef CTR_ATLAS
    if (ctr_collect && eligible && b->draw==2) ctr_prism_idx_tests+=e-*end;
#endif
    *at=j; *end=e;
    if (ctr_collect && !s->bound) {
        ctr_rigid_points+=m->count;
        ctr_gpu_points+=m->count;
        if (hit) ctr_rigid_reused+=m->count;
        if (i>=ctr_rigid.primary) {
            ctr_extra_points+=m->count;
            if (hit) ctr_extra_hits+=m->count;
            if (move[4] || move[5]) ctr_extra_scroll+=m->count;
        }
    }
    s->bound=1;
    ++ctr_rigid.draws;
    return 1;
}
