#include "system/summit.h"
#include "system/prism.h"
#ifndef CTR_RIGID_PROJECTION
#define CTR_RIGID_PROJECTION(m) ((m)->lighting)
#endif
static unsigned ctr_prism_idx_hits,ctr_prism_idx_tests;
void ctr_prism_geom_stats(unsigned *hits,unsigned *tests)
{
    *hits=ctr_prism_idx_hits; *tests=ctr_prism_idx_tests;
    ctr_prism_idx_hits=ctr_prism_idx_tests=0;
}
/* Large opaque GX lists keep an indexed copy at the end of the existing
 * vertex allocation. A moving camera only needs four clip-space deltas.
 * Indices still come from the live, culled and depth-sorted polygons. */
enum { CTR_RIGID_BASE=PICA_CORNERS-6144, CTR_RIGID_SPANS=48 };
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
    u8 owner,resident,bound,previous;
#ifdef CTR_ATLAS
    CtrScenery *block;
#endif
    CtrUvPose uv;
} CtrRigidSpan;
/* Match the existing renderer's 48 rigid draws. Only the descriptors
 * grow. Both stream formats still reserve precisely 6144 vertices. */
typedef unsigned long long CtrRigidMask;
static inline unsigned ctr_rigid_index(CtrRigidMask m)
{
    return (u32)m ? __builtin_ctz((u32)m) : 32u+__builtin_ctz((u32)(m>>32));
}

/* The slot map and the 32-vertex lookup bins depend on source ranges
 * and deduplication only. A camera pan, UV shift or material edit is
 * validated by ctr_rigid_stage before it can reuse the actual vertices. */
typedef struct {
    const CtrMesh *mesh;
    u32 first;
    u8 owner,resident;
} CtrSlotRange;
#ifndef __3DS__
static unsigned ctr_layout_hits;
#endif
static struct {
    CtrRigidSpan span[CTR_RIGID_SPANS];
    CtrRigidSpan extra[CTR_RIGID_SPANS];
    CtrResident gpu[CTR_RIGID_SPANS];
    unsigned n,next,draws,candidates,primary,hint;
    u8 heads[64];
    /* Most plain draw ranges do not start at a resident mesh. These
     * bins are rebuilt for each layout, never keys for persistent data. */
    u8 bins[PICA_CORNERS/32];
    CtrRigidMask valid,bound;
    CtrSlotRange ranges[CTR_RIGID_SPANS];
    unsigned retained;
} ctr_rigid;
_Static_assert(CTR_RIGID_SPANS<64,"one bit per resident mesh");

static void ctr_rigid_reset(void)
{
    ctr_rigid.n=0;
    memset(ctr_rigid.heads,0,sizeof ctr_rigid.heads);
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
#ifdef CTR_OBJECT
    ++ctr_object.arena;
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

/* Repeated placements of the same lit mesh can draw from a single upload.
 * Lighting and projection have the same generation. Texture dimensions,
 * translation and stereo are checked again at each draw. A hash collision
 * only costs a search. The actual key is the immutable decoded packet. */
static int ctr_rigid_append(CtrRigidSpan *s)
{
    const CtrMesh *m=s->mesh;
    const u32 key=((u32)(uintptr_t)m*0x9e3779b9u)>>26;
    for (unsigned link=ctr_rigid.heads[key];link;) {
        const CtrRigidSpan *other=ctr_rigid.span+link-1;
        if (other->mesh==m && other->generation==s->generation &&
            !memcmp(other->uv.shape,s->uv.shape,sizeof s->uv.shape)) {
            s->owner=other->owner;
            ++ctr_rigid.n;
            return 1;
        }
        link=other->previous;
    }
    if (m->count>PICA_CORNERS-ctr_rigid.next) return 0;
    s->previous=ctr_rigid.heads[key];
    ctr_rigid.heads[key]=ctr_rigid.n+1;
    s->owner=ctr_rigid.n++;
    ctr_rigid.next+=m->count;
    return 1;
}

static void ctr_rigid_record(const CtrMesh *m,u32 first,const fx32 *shift)
{
    if (ctr_rigid.n==CTR_RIGID_SPANS || ctr_rigid.next<CTR_RIGID_BASE) return;
    CtrRigidSpan *s=&ctr_rigid.span[ctr_rigid.n];
    *s=(CtrRigidSpan){.mesh=m,.first=first,
                      .generation=CTR_RIGID_PROJECTION(m)->generation,.uv=ctr_rigid_uv(NULL)};
    if (!ctr_rigid_append(s)) return;
    memcpy(s->shift,shift,sizeof s->shift);
#ifdef CTR_ATLAS
    s->block=ctr_atlas_block(m,first);
#endif
}

/* Large static lists keep their original slots and priority. Smaller
 * scenery and scrolling lists use the tail space left at the swap. */
static void ctr_rigid_candidate(const CtrMesh *m,u32 first,const fx32 *shift,const fx32 *uv)
{
    unsigned slot=ctr_rigid.candidates;
    if (slot==CTR_RIGID_SPANS) {
        /* A late scrolling or large shape may displace an optional
         * small candidate. No candidate has been bound or staged yet. */
        if (m->count<48) return;
        do {
            if (!slot) return;
        } while (ctr_rigid.extra[--slot].mesh->count>=48);
    } else ++ctr_rigid.candidates;
    CtrRigidSpan *s=ctr_rigid.extra+slot;
    *s=(CtrRigidSpan){.mesh=m,.first=first,.generation=CTR_RIGID_PROJECTION(m)->generation,
                      .uv=ctr_rigid_uv(uv)};
    memcpy(s->shift,shift,sizeof s->shift);
#ifdef CTR_ATLAS
    s->block=ctr_atlas_block(m,first);
#endif
}

/* Keep the physical PICA slot when visibility, order or the number of
 * placements changes. Reserve hits first so an earlier new draw cannot
 * evict geometry later in the stream. Only the small descriptors are
 * searched, with a single probe for the usual unchanged order. */
static int ctr_rigid_layout(void)
{
    CtrRigidMask free_old=ctr_rigid.valid,claimed=0,missing=0;
    for (unsigned i=0;i<ctr_rigid.n;++i) {
        CtrRigidSpan *s=ctr_rigid.span+i;
        if (s->owner!=i) continue;
        unsigned k=i;
        if (!(free_old&(1ull<<k)) || ctr_rigid.gpu[k].mesh!=s->mesh) {
            CtrRigidMask choices=free_old;
            while (choices) {
                k=ctr_rigid_index(choices);
                if (ctr_rigid.gpu[k].mesh==s->mesh) break;
                choices&=choices-1;
            }
            if (!choices) {
                missing|=1ull<<i;
                continue;
            }
        }
        s->resident=k;
        claimed|=1ull<<k;
        free_old&=~(1ull<<k);
    }
    unsigned next=CTR_RIGID_BASE;
    for (;missing;missing&=missing-1) {
        CtrRigidSpan *s=ctr_rigid.span+ctr_rigid_index(missing);
        /* First fit between retained ranges. Advance monotonically so
         * adjacent additions need only a single pass over the old hits. */
        for (CtrRigidMask scan=claimed;scan;) {
            const CtrResident *r=ctr_rigid.gpu+ctr_rigid_index(scan);
            const u32 end=r->slot+r->mesh->count;
            if (next<end && next+s->mesh->count>r->slot) {
                next=end;
                scan=claimed;
            } else scan&=scan-1;
        }
        if (s->mesh->count>PICA_CORNERS-next) return 0;
        /* A hidden object survives if its range wasn't overwritten. */
        for (CtrRigidMask scan=free_old;scan;scan&=scan-1) {
            const unsigned k=ctr_rigid_index(scan);
            const CtrResident *r=ctr_rigid.gpu+k;
            if (next<r->slot+r->mesh->count && next+s->mesh->count>r->slot)
                free_old&=~(1ull<<k);
        }
        const CtrRigidMask spare=~(claimed|free_old)&((1ull<<CTR_RIGID_SPANS)-1);
        unsigned k=ctr_rigid_index(spare ? spare : free_old);
        free_old&=~(1ull<<k);
        claimed|=1ull<<k;
        s->resident=k;
        ctr_rigid.gpu[k]=(CtrResident){.mesh=s->mesh,.slot=next};
        next+=s->mesh->count;
    }
    ctr_rigid.valid=claimed|free_old;
    return 1;
}

static int ctr_rigid_retain(void)
{
    if (!ctr_rigid.valid || ctr_rigid.retained!=ctr_rigid.n) return 0;
    for (unsigned i=0;i<ctr_rigid.n;++i) {
        const CtrSlotRange *r=ctr_rigid.ranges+i;
        CtrRigidSpan *s=ctr_rigid.span+i;
        if (s->mesh!=r->mesh || s->first!=r->first || s->owner!=r->owner) return 0;
        s->resident=r->resident;
        s->slot=ctr_rigid.gpu[r->resident].slot;
        s->bound=0;
    }
#ifndef __3DS__
    ++ctr_layout_hits;
#endif
    return 1;
}

/* The first slot that a swap's own vertices must leave alone. */
static unsigned ctr_rigid_floor(void)
{
    return ctr_rigid.valid ? CTR_RIGID_BASE : PICA_CORNERS;
}

static int ctr_rigid_begin(unsigned polys)
{
    /* The same slot number addresses different bytes after a stride
     * change. Drop all old residency, including unclaimed tail slots. */
    static int last_mono;
    if (last_mono!=pica_mono_stream) {
        ctr_rigid.valid=0;
        last_mono=pica_mono_stream;
    }
    /* Even if every polygon falls back, the dynamic stream must fit
     * below the reserved tail. Deferred captures have a separate layout. */
    if (polys>CTR_RIGID_BASE/4 || ctr_skin.n) {
        ctr_rigid.valid=0;
        return 0;
    }
    if ((!ctr_rigid.n && !ctr_rigid.candidates) || !pica_rigid_available()) return 0;
    ctr_rigid.primary=ctr_rigid.n;
    /* Preserve the old priority for large or scrolling geometry.
     * Admit small, repeated scenery only if space remains after it. */
    for (unsigned small=0;small<2;++small) {
        for (unsigned j=0;j<ctr_rigid.candidates && ctr_rigid.n<CTR_RIGID_SPANS;++j) {
            if ((ctr_rigid.extra[j].mesh->count<48)!=small) continue;
            CtrRigidSpan *s=ctr_rigid.span+ctr_rigid.n;
            *s=ctr_rigid.extra[j];
            ctr_rigid_append(s);
        }
    }
    ctr_rigid.candidates=0;
    if (!ctr_rigid.n) return 0;
    ctr_rigid.hint=ctr_rigid.draws=0;
    ctr_rigid.bound=0;
    /* Only a successful layout below can set valid after an invalidation.
     * A partial match falls through and overwrites all temporary slots. */
    if (ctr_rigid_retain()) return 1;
    /* Fragmentation cannot prevent a draw. Repack only on exhaustion
     * and before any PICA draw can reference the new layout. */
    if (!ctr_rigid_layout()) {
        unsigned next=CTR_RIGID_BASE;
        ctr_rigid.valid=0;
        for (unsigned i=0;i<ctr_rigid.n;++i) {
            CtrRigidSpan *s=ctr_rigid.span+i;
            if (s->owner!=i) continue;
            s->resident=i;
            ctr_rigid.gpu[i]=(CtrResident){.mesh=s->mesh,.slot=next};
            ctr_rigid.valid|=1ull<<i;
            next+=s->mesh->count;
        }
    }
    if (ctr_rigid.n>=8) memset(ctr_rigid.bins,0,sizeof ctr_rigid.bins);
    for (unsigned i=0;i<ctr_rigid.n;++i) {
        CtrRigidSpan *s=ctr_rigid.span+i;
        if (ctr_rigid.n>=8 && s->first<PICA_CORNERS) {
            unsigned end=s->first+s->mesh->count;
            if (end>PICA_CORNERS) end=PICA_CORNERS;
            for (unsigned k=s->first>>5;k<(end+31)>>5;++k) {
                u8 *bin=ctr_rigid.bins+k;
                *bin=*bin ? 255 : i+1;
            }
        }
        s->resident=ctr_rigid.span[s->owner].resident;
        s->slot=ctr_rigid.gpu[s->resident].slot;
        s->bound=0;
        ctr_rigid.ranges[i]=(CtrSlotRange){s->mesh,s->first,s->owner,s->resident};
    }
    ctr_rigid.retained=ctr_rigid.n;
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
    for (u32 n=0;n<count;++n,++v)
        pica_store(out,n,(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
            ((float)v->z-(float)v->w)*(1.f/8192),v->w*(1.f/4096),
            v->s*du,1.f-v->t*dv,stereo && v->ctr_perspective==1 && v->w>0 ? 1.f : 0.f,
            v->r,v->g,v->b,31});
}

static int ctr_rigid_stage(const G3dGeom *g,u32 *at,PicaVertex *buffer,
                           u16 *elements,unsigned *end,float du,float dv,
                           int stereo,float *move)
{
    if (ctr_rigid.draws>=CTR_RIGID_SPANS) return 0;
    const G3dPoly *p=g->polys+*at;
    const u32 first=g->idx[p->first];
    /* Opaque map runs usually arrive in the same order as submission.
     * A material split or a different sort still uses the exact range. */
    unsigned i=ctr_rigid.hint;
    if (i>=ctr_rigid.n || first-ctr_rigid.span[i].first>=ctr_rigid.span[i].mesh->count) {
        unsigned bin=ctr_rigid.n>=8 && first<PICA_CORNERS ? ctr_rigid.bins[first>>5] : 255;
        if (bin!=255) {
            if (!bin) return 0;
            i=bin-1;
            if (first-ctr_rigid.span[i].first>=ctr_rigid.span[i].mesh->count) return 0;
        } else {
            for (i=0;i<ctr_rigid.n;++i)
                if (first-ctr_rigid.span[i].first<ctr_rigid.span[i].mesh->count) break;
            if (i==ctr_rigid.n) return 0;
        }
    }
    ctr_rigid.hint=i+1;
    CtrRigidSpan *s=ctr_rigid.span+i;
    CtrResident *r=ctr_rigid.gpu+s->resident;
    const CtrRigidMask binding=1ull<<s->resident;
    const CtrMesh *m=s->mesh;
    if (CTR_RIGID_PROJECTION(m)->generation!=s->generation || !CTR_RIGID_PROJECTION(m)->offsets) return 0;
    const int ds=s->uv.origin[0]-r->uv.origin[0];
    const int dt=s->uv.origin[1]-r->uv.origin[1];
    int hit=r->ready && r->generation==s->generation &&
                  r->du==du && r->dv==dv && r->stereo==stereo &&
                  !memcmp(r->uv.shape,s->uv.shape,sizeof s->uv.shape) &&
                  ds>=-16384 && ds<=16384 && dt>=-16384 && dt<=16384;
#ifdef CTR_ATLAS
    /* Uploading a replacement (including a new stereo or fixed slot)
     * reads the current GX positions. Only movable hits can skip them. */
    if ((!hit || r->ready!=CTR_SLOT_MOVABLE) && s->block && s->block->deferred)
        ctr_pan_restore(s->block,g->verts+s->first);
#endif
    if (CTR_SUMMIT_ACTIVE && r->ready>=CTR_SLOT_PROBE) {
        if (hit && !ds && !dt && !memcmp(r->anchor,s->shift,sizeof r->anchor)) {
            hit=r->ready==CTR_SLOT_FIXED;
            if (!hit) {
                if (ctr_rigid.bound&binding) return 0;
                ctr_fixed_upload(pica_at(buffer,s->slot),g->verts+s->first,m->count,du,dv,stereo);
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
        if (ctr_rigid.bound&binding) return 0;
        r->ready=CTR_SLOT_EMPTY;
        memcpy(r->anchor,s->shift,sizeof r->anchor);
        r->du=du; r->dv=dv; r->stereo=stereo;
        r->uv=s->uv;
        r->generation=s->generation;
        r->min_w=0x7fffffff;
        const G3dVertex *v=g->verts+s->first;
        PicaVertex *out=pica_at(buffer,s->slot);
        for (u32 n=0;n<m->count;++n,++v) {
            if ((u32)v->x+0x200000u>=0x400000u || (u32)v->y+0x200000u>=0x400000u ||
                (u32)v->z+0x200000u>=0x400000u || (u32)v->w+0x200000u>=0x400000u ||
                (u32)v->s+32768u>65535u || (u32)v->t+32768u>65535u) {
                if (CTR_SUMMIT_ACTIVE) r->ready=CTR_SLOT_PROBE;
                return 0;
            }
            if (v->w<r->min_w) r->min_w=v->w;
            pica_store(out,n,(PicaVertex){v->x*(1.f/4096),v->y*(1.f/4096),
                (v->z-v->w)*(1.f/8192),v->w*(1.f/4096),
                v->s*du,1.f-v->t*dv,stereo ? 1.f : 0.f,v->r,v->g,v->b,31});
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
    if (b && r->ready==CTR_SLOT_MOVABLE) {
        b->movable=1;
        if (ctr_collect && !s->bound && b->deferred) ctr_scenery_verts+=m->count;
    }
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
    ctr_rigid.bound|=binding;
    ++ctr_rigid.draws;
    return 1;
}
