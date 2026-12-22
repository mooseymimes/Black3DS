#include <stddef.h>
#include "system/words.h"
/* Predecode complete DS display lists into object-space vertices.
 * The cache owns the source bytes and compares all of them on every hit.
 * Material lighting and transformed copies have independent live keys. */
/* The 95 Nuvema lists occupy 377,348 bytes before storing projections.
 * Bound decoded data separately so stale lists cannot fill the pose area. */
enum { CTR_MESH_LIMIT = 384 * 1024, CTR_MESH_ARENA = CTR_MESH_LIMIT + 192 * 1024,
       CTR_MESH_BATCH = 1, CTR_MESH_END = 2,
       CTR_MESH_RGB = 4, CTR_MESH_ST = 8, CTR_MESH_NORMAL = 16, CTR_MESH_MIXED = 32 };
typedef struct {
    fx32 x,y,z;
    s16 s,t;
    u8 r,g,b,flags;
    u8 slot,mode;
    u16 reuse;
    u32 normal;
} CtrPoint;

typedef struct { fx32 x,y,z,w; } CtrOffset;
typedef struct {
    fx32 basis[12];
    unsigned generation, projected;
    CtrOffset *offsets;
} CtrProjection;
typedef struct {
    CtrProjection projection;
    G3dLight light;
    fx32 direction[12];
    unsigned mask;
#ifdef CTR_OBJECT
    unsigned colors,changed,restless;
#endif
} CtrLighting;

typedef struct CtrMesh {
    struct CtrMesh *next;
    u32 words, count, commands, op_count[6];
    u32 scale[3], scaled;
    u32 slots, batches, ready, polygons;
    const u32 *ends;
    unsigned char *key;
    G3dVertex *vertices;
    CtrLighting *lighting;
#ifdef CTR_OBJECT
    u32 elements,triangles,object,trusted;
    const u32 *source;
    s16 lo[3],hi[3];
#endif
    CtrPoint points[];
} CtrMesh;

static CtrMesh *ctr_mesh_index[512];
static unsigned char *ctr_mesh_pool;
static u32 ctr_mesh_size;
static u32 ctr_pose_end=CTR_MESH_ARENA;
static u32 ctr_pool_size=CTR_MESH_ARENA;
#ifndef __3DS__
static u32 ctr_mesh_hits, ctr_pose_hits;
#endif

static s32 ctr_mesh_s10(u32 word) { return (s32)(word << 22) >> 22; }

/* Seams and strip boundaries repeat positions with different UVs or
 * colours. Record a backwards distance within this immutable list, never
 * a transformed vertex or a pointer into the growable geometry buffer.
 * Slot zero is the entry transform. Nonzero slots use a constant scale,
 * and no accepted operation can write any stack slot. */
static void __attribute__((noinline)) ctr_mesh_find_repeats(CtrMesh *m)
{
    if (m->count < 12) return;
    u16 recent[2048];
    const u32 bins = m->count < 128 ? 128 : m->count < 512 ? 512 : 2048;
    memset(recent,0,bins*sizeof(*recent));
    for (u32 i=0;i<m->count;++i) {
        CtrPoint *p=m->points+i;
        const u32 h=(u32)p->x*0x9e3779b9u + (u32)p->y*0x85ebca6bu +
                    (u32)p->z*0xc2b2ae35u + (u32)p->slot*0x27d4eb2du;
        u16 *bucket=recent+((h>>21)&(bins-1));
        if (*bucket) {
            const CtrPoint *q=m->points+(*bucket-1);
            if (p->x==q->x && p->y==q->y && p->z==q->z && p->slot==q->slot)
                p->reuse=(u16)(i+1-*bucket);
        }
        /* The 12,288-word list limit bounds the number of points. */
        *bucket=(u16)(i+1);
    }
}

/* Accept only runs which end with a vertex and END. A scale must follow
 * a restore and have the same factors across the list. Reject anything
 * stateful that we cannot replay. This parser never changes GX state. */
static int ctr_mesh_decode(CtrMesh *m,const u32 *src,u32 count,u32 capacity)
{
    CtrPoint p={0};
    int open=0, pending=0, changed=0;
    memset(m,0,sizeof(*m));
    m->words=count;
    while (count) {
        u32 ops=*src++;
        --count;
        for (;ops;ops>>=8) {
            u32 op=ops&255;
            if (!op) continue;
            u32 n=param_count(op);
            if (n>count) return 0;
            const u32 *a=src;
            src+=n;
            count-=n;
            m->commands++;
            switch (op) {
            case 0x40:
                if (open) return 0;
                open=1;
                m->batches++;
                p.mode=*a&3;
                p.flags|=CTR_MESH_BATCH;
                break;
            case 0x41:
                if (!open || (p.flags&CTR_MESH_BATCH)) return 0;
                m->points[m->count-1].flags|=CTR_MESH_END;
                open=0;
                break;
            case 0x14:
                if (pending || (p.flags&(CTR_MESH_NORMAL|CTR_MESH_MIXED))) return 0;
                p.slot=1+(*a&31u);
                m->slots|=1u<<(p.slot-1);
                pending=1;
                break;
            case 0x1b:
                if (pending!=1) return 0;
                if (!m->scaled) memcpy(m->scale,a,sizeof m->scale);
                else if (memcmp(m->scale,a,sizeof m->scale)) return 0;
                pending=2;
                break;
            case 0x20:
                if (p.flags&CTR_MESH_NORMAL) return 0;
                p.r=(*a&31)*255/31;
                p.g=((*a>>5)&31)*255/31;
                p.b=((*a>>10)&31)*255/31;
                p.flags|=CTR_MESH_RGB;
                changed=1;
                break;
            case 0x21:
                if (!open || m->slots) return 0;
                /* Some maps store both baked colours and normals. With
                 * lights off NORMAL changes only the normal register.
                 * Keep the last one and recheck the light mask on every
                 * submission before allowing this form to execute. */
                if (p.flags&CTR_MESH_RGB) {
                    if (m->count && !(m->points[0].flags&CTR_MESH_RGB)) return 0;
                    p.flags|=CTR_MESH_MIXED;
                } else {
                    if (m->count && !(p.flags&CTR_MESH_NORMAL)) return 0;
                    p.flags|=CTR_MESH_NORMAL;
                }
                p.normal=*a;
                changed=1;
                break;
            case 0x22:
                p.s=(s16)*a; p.t=(s16)(*a>>16);
                p.flags|=CTR_MESH_ST;
                changed=1;
                break;
            case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: case 0x28:
                if (!open || (!m->count && op>0x24)) return 0;
                if (pending) {
                    if (m->scaled && m->scaled!=(u32)pending) return 0;
                    m->scaled=pending;
                    pending=0;
                }
                if (op==0x23) {
                    p.x=(s16)*a; p.y=(s16)(*a>>16); p.z=(s16)a[1];
                } else if (op==0x24) {
                    p.x=ctr_mesh_s10(*a)*64; p.y=ctr_mesh_s10(*a>>10)*64;
                    p.z=ctr_mesh_s10(*a>>20)*64;
                } else if (op==0x28) {
                    p.x+=ctr_mesh_s10(*a); p.y+=ctr_mesh_s10(*a>>10);
                    p.z+=ctr_mesh_s10(*a>>20);
                } else {
                    if (op!=0x27) p.x=(s16)*a;
                    if (op!=0x26) p.y=(s16)(op==0x27 ? *a : *a>>16);
                    if (op!=0x25) p.z=(s16)(*a>>16);
                }
                if (m->count==capacity) return -1;
                m->op_count[op-0x23]++;
                m->points[m->count++]=p;
                p.flags&=~CTR_MESH_BATCH;
                changed=0;
                break;
            default: return 0;
            }
        }
    }
    return m->count && !pending && !open && !changed;
}

/* A static precoloured model can use the same clip offsets, visibility
 * reductions and PICA slots as a lit mesh. Both attributes are supplied
 * before the first vertex. No inherited colour, UV or bone can go stale.
 * Only reserve the projection metadata, inside the existing arena. */
#ifdef CTR_SCENERY
static inline int ctr_mesh_baked(const CtrMesh *m)
{
    const u32 attrs=CTR_MESH_RGB|CTR_MESH_ST;
    return !m->slots && m->count>=32 && (m->points->flags&attrs)==attrs;
}
#endif

static u32 ctr_mesh_extra(const CtrMesh *m)
{
    if (m->points[0].flags&CTR_MESH_NORMAL) return sizeof(CtrLighting);
#ifdef CTR_SCENERY
    if (ctr_mesh_baked(m)) return sizeof(CtrProjection);
#endif
    return 0;
}

/* Called only on a lit or eligible baked list. Short lit commands use
 * their own storage, so take the explicit pointer for that case. */
static inline CtrProjection *ctr_mesh_projection(const CtrMesh *m)
{
    return m->lighting ? &m->lighting->projection : (CtrProjection *)(m->ends+m->batches);
}

/* A read-only probe never recycles mesh storage or publishes a partial
 * draw. Both callers validate the input length before sampling words. */
static inline u32 ctr_mesh_bucket(const u32 *words,u32 count)
{
    return (words[1]^words[count/2]^words[count-2]^count)*0x9e3779b9u>>23;
}

static inline CtrMesh *ctr_mesh_cached(const u32 *words,u32 count,u32 key)
{
    for (CtrMesh *m=ctr_mesh_index[key];m;m=m->next) {
        if (m->words!=count) continue;
        const u32 *kept=(const u32 *)(m->points+m->count);
#ifdef CTR_OBJECT
        /* Static lists are megabytes of reads per second. A list sent from
         * the same address again is checked at spread out words, and in full
         * on every 32nd submission. */
        if (m->object && m->source==words && m->trusted && pica_object_mode) {
            const u32 step=1+count/32;
            u32 changed=0;
            for (u32 i=m->trusted%step;i<count;i+=step) changed|=kept[i]^words[i];
            if (!changed) { --m->trusted; return m; }
            m->trusted=0;
        }
        if (ctr_words_equal(kept,words,count)) {
            m->source=words;
            m->trusted=31;
            return m;
        }
#else
        if (ctr_words_equal(kept,words,count)) return m;
#endif
    }
    return NULL;
}

#ifdef CTR_OBJECT
/* Whether the whole list can live in a 16-bit object-space buffer. */
static void ctr_mesh_shape(CtrMesh *m)
{
    const u32 flags=m->points->flags;
    m->elements=m->triangles=0;
    for (u32 j=0,begin=0;j<m->batches;++j) {
        const u32 mode=m->points[begin].mode,n=m->ends[j]-begin,quad=mode&1;
        begin=m->ends[j];
        if (n<3+quad) continue;
        const u32 count=mode==0 ? n/3 : mode==1 ? n/4 : mode==2 ? n-2 : (n-2)/2;
        m->elements+=count*(3+quad);
        m->triangles+=count*(1+quad);
    }
    fx32 lo[3]={INT32_MAX,INT32_MAX,INT32_MAX},hi[3]={INT32_MIN,INT32_MIN,INT32_MIN};
    for (u32 i=0;i<m->count;++i) {
        const fx32 *p=&m->points[i].x;
        for (u32 k=0;k<3;++k) {
            if (p[k]<lo[k]) lo[k]=p[k];
            if (p[k]>hi[k]) hi[k]=p[k];
        }
    }
    const int single=!m->slots || (m->points->slot && !(m->slots&(m->slots-1)));
    m->object=single && m->polygons && m->count>=CTR_OBJECT_MIN && (flags&CTR_MESH_ST) &&
              (flags&(CTR_MESH_RGB|CTR_MESH_NORMAL));
    for (u32 k=0;k<3;++k) {
        if (lo[k]<INT16_MIN || hi[k]>INT16_MAX) m->object=0;
        m->lo[k]=(s16)lo[k]; m->hi[k]=(s16)hi[k];
    }
}
#endif

static CtrMesh *ctr_mesh_lookup(const u32 *words,u32 count)
{
    static int unavailable;
    if (count<12 || count>12288 || unavailable) return NULL;
    /* Reject matrix loads and other non-mesh transfers before probing
     * the cache. Keep leading NOPs for the full decoder. */
    const u32 first=words[0]&255;
    if (first && first!=0x40 && first!=0x14 && first!=0x20 && first!=0x22) return NULL;
    if (!ctr_mesh_pool) {
        ctr_mesh_pool=malloc(CTR_MESH_ARENA);
        if (!ctr_mesh_pool) {
            ctr_pool_size=ctr_pose_end=CTR_MESH_LIMIT;
            ctr_mesh_pool=malloc(CTR_MESH_LIMIT);
        }
        if (!ctr_mesh_pool) { unavailable=1; return NULL; }
    }
    const u32 key=ctr_mesh_bucket(words,count);
    CtrMesh *cached=ctr_mesh_cached(words,count,key);
    if (cached) return cached;

    /* Large skinned models can exceed 8,000 words but use fewer than
     * 2,000 vertices. Charge the actual record count, including source
     * bytes. If a list won't fit, recycle once and retry in an empty pool. */
    CtrMesh *m;
    const u32 fixed=sizeof(CtrMesh)+count*4;
    for (;;) {
        u32 available=(ctr_pose_end<CTR_MESH_LIMIT ? ctr_pose_end : CTR_MESH_LIMIT)-ctr_mesh_size;
        if (available>=sizeof(CtrMesh)) {
            m=(CtrMesh *)(ctr_mesh_pool+ctr_mesh_size);
            int ok=ctr_mesh_decode(m,words,count,(available-sizeof(CtrMesh))/sizeof(CtrPoint));
            if (!ok) return NULL;
            if (ok>0 && fixed+m->count*sizeof(CtrPoint)+m->batches*sizeof(u32)+ctr_mesh_extra(m)<=available) break;
        }
        /* Decoded lists have priority over transformed copies. Drop only
         * the latter first, including every reference to the recycled tail. */
        if (ctr_pose_end<ctr_pool_size && ctr_pose_end<CTR_MESH_LIMIT) {
            for (u32 i=0;i<512;++i)
                for (CtrMesh *it=ctr_mesh_index[i];it;it=it->next) {
                    it->key=NULL;
                    it->vertices=NULL;
                    it->ready=0;
                    if (ctr_mesh_extra(it)) {
                        CtrProjection *projection=ctr_mesh_projection(it);
                        projection->offsets=NULL;
                        projection->projected=0;
                    }
                }
            ctr_pose_end=ctr_pool_size;
            continue;
        }
        if (!ctr_mesh_size) return NULL;
#ifdef CTR_SKIN
        /* No deferred shape or uploaded key may refer to a recycled list. */
        ctr_skin_materialize();
        ctr_skin_invalidate();
#endif
#ifdef CTR_RIGID
        ctr_rigid_invalidate();
#endif
        memset(ctr_mesh_index,0,sizeof ctr_mesh_index);
        ctr_mesh_size=0;
        ctr_pose_end=ctr_pool_size;
    }
    ctr_mesh_find_repeats(m);
    memcpy(m->points+m->count,words,count*4);
    u32 *ends=(u32 *)(m->points+m->count)+count;
    m->ends=ends;
    /* A truncated GX batch must never reuse a complete GPU index range. */
    for (u32 i=0,begin=0;i<m->count;++i) {
        if (!(m->points[i].flags&CTR_MESH_END)) continue;
        *ends++=i+1;
        const u32 n=i+1-begin, mode=m->points[i].mode;
        if (n>=3+(mode&1))
            m->polygons+=mode==0 ? n/3 : mode==1 ? n/4 : mode==2 ? n-2 : (n-2)/2;
        begin=i+1;
    }
#ifdef CTR_OBJECT
    ctr_mesh_shape(m);
#endif
    const u32 extra=ctr_mesh_extra(m);
    if (extra) {
        if (m->points[0].flags&CTR_MESH_NORMAL) m->lighting=(CtrLighting *)ends;
        memset(ends,0,extra);
    }
    m->next=ctr_mesh_index[key];
    ctr_mesh_index[key]=m;
    ctr_mesh_size+=sizeof(*m)+m->count*sizeof(CtrPoint)+count*4+m->batches*sizeof(u32)+extra;
    return m;
}

static inline fx32 ctr_mesh_dot(const fx32 *c,fx32 x,fx32 y,fx32 z)
{
    return (fx32)(((s64)x*c[0]+(s64)y*c[4]+(s64)z*c[8])>>12)+c[12];
}

static void ctr_mesh_restore(G3dGx *gx,const CtrMesh *m,u32 slot)
{
    g3d_mtx_stack_restore(&gx->mtx,slot-1);
    if (m->scaled==2) g3d_gx_exec(gx,0x1b,m->scale);
}

/* The decoded records grow upward. Use only spare bytes at the opposite
 * end for vertex copies. Leave scratch room to reject short non-mesh lists
 * without disturbing these copies. All records have word alignment. */
static void *ctr_pose_alloc(u32 bytes)
{
    if (bytes+1024>ctr_pose_end-ctr_mesh_size) return NULL;
    ctr_pose_end-=bytes;
    return ctr_mesh_pool+ctr_pose_end;
}

/* A byte-for-byte key for this decoded list. The positions in stack
 * slots are read-only and scale is part of the list. The vector stack
 * only matters for the final restore, which always uses live matrices.
 * Colour and texture coordinates are inherited up to their first write. */
typedef struct {
    u32 rgb, transformed;
    s32 s,t;
    fx32 kx,ky,sx;
    G3dMtx proj, tex, pos[1+G3D_POS_STACK_DEPTH];
} CtrPoseKey;

static G3dVertex *ctr_mesh_pose(CtrMesh *m,const G3dGx *gx,u32 inherited)
{
    static CtrPoseKey key;
    /* Checking several bones can cost as much as transforming a small
     * moving strip. Keep those draws on the per-submission path. */
    if (m->count<(m->slots ? 96u : 32u)) return NULL;
    const u32 flags=m->points[0].flags;
    key.rgb=flags&CTR_MESH_RGB ? 0 : inherited;
    key.s=flags&CTR_MESH_ST ? 0 : gx->cs;
    key.t=flags&CTR_MESH_ST ? 0 : gx->ct;
    key.transformed=(gx->teximage>>30)==1;
    if (key.transformed) key.tex=gx->mtx.tex;
    else memset(&key.tex,0,sizeof key.tex);
    g3d_mtx_view_scale(&key.kx,&key.ky);
    key.sx=g3d_mtx_view_shift();
    key.proj=gx->mtx.proj;
    u32 n=0;
    if (!m->points[0].slot) key.pos[n++]=gx->mtx.pos;
    for (u32 mask=m->slots;mask;mask&=mask-1)
        key.pos[n++]=gx->mtx.pos_stack[__builtin_ctz(mask)];
    const u32 bytes=offsetof(CtrPoseKey,pos)+n*sizeof(G3dMtx);
    if (!m->key || memcmp(m->key,&key,bytes)) {
        if (!m->key) m->key=ctr_pose_alloc(bytes);
        if (m->key) memcpy(m->key,&key,bytes);
        m->ready=0;
        return NULL;
    }
    /* Wait for a repeated pose before copying any vertices. Skinned
     * meshes with a new animation pose every frame pay only the key cost. */
    if (!m->vertices) {
        m->vertices=ctr_pose_alloc(m->count*sizeof(G3dVertex));
        if (!m->vertices) return NULL;
    }
    return m->vertices;
}

/* Rebuild polygons and indices at the live vertex base. Their state
 * (pending attributes, texture, palette) can change on every submission. */
static void ctr_mesh_batches(G3dGx *gx,const CtrMesh *m)
{
    G3dGeom *g=gx->out;
    const u32 base=g->n_verts;
    for (u32 i=0;i<m->batches;++i) {
        const u32 mode=m->points[g->n_verts-base].mode;
        g3d_gx_exec(gx,0x40,&mode);
        g->n_verts=base+m->ends[i];
        gx->batch_count=g->n_verts-gx->batch_first;
        g3d_gx_exec(gx,0x41,NULL);
    }
}

#ifdef CTR_SKIN
#include "system/fifo/skin.inc"
#endif

static void ctr_mesh_replay(G3dGx *gx,const CtrMesh *m)
{
    G3dGeom *g=gx->out;
    memcpy(g->verts+g->n_verts,m->vertices,m->count*sizeof(G3dVertex));
    ctr_mesh_batches(gx,m);
    const u32 slot=m->points[m->count-1].slot;
    if (slot) ctr_mesh_restore(gx,m,slot);
    (void)g3d_mtx_stack_clip(&gx->mtx);
#ifdef __3DS__
    if (ctr_collect) { ++ctr_pose_hits; ctr_pose_points+=m->count; }
#else
    ++ctr_pose_hits;
#endif
}

/* Every stack entry is read-only throughout this restricted list. Compute
 * a clip transform once per used slot, only for this submission. The final
 * position/vector registers must still reflect the last restore. */
static void ctr_mesh_transform(G3dGx *gx,const CtrMesh *m,u32 inherited)
{
    G3dGeom *g=gx->out;
    const u8 perspective=!!(gx->mtx.proj.m[3]|gx->mtx.proj.m[7]|gx->mtx.proj.m[11]);
    static G3dMtx clips[G3D_POS_STACK_DEPTH];
    u32 valid=0, physical=0, slot=~0u;
    const fx32 *c=NULL;
    const CtrPoint *p=m->points;
    G3dVertex *v=g->verts+g->n_verts;
#ifdef CTR_JOINT
    const u32 joint_base=g->n_verts;
    const int record=perspective && ctr_joint_candidate(gx,m);
    G3dMtx entry;
    if (record && !p->slot) entry=*g3d_mtx_stack_clip(&gx->mtx);
#endif
    for (u32 i=0;i<m->count;i++,p++,v++) {
        if (p->flags&CTR_MESH_BATCH) {
            u32 mode=p->mode;
            g3d_gx_exec(gx,0x40,&mode);
        }
        if (p->slot!=slot) {
            slot=p->slot;
            if (slot) {
                u32 mask=1u<<(slot-1);
                if (!(valid&mask)) {
                    valid|=mask;
                    ctr_mesh_restore(gx,m,slot);
                    physical=slot;
                    clips[slot-1]=*g3d_mtx_stack_clip(&gx->mtx);
                }
                c=clips[slot-1].m;
            } else c=g3d_mtx_stack_clip(&gx->mtx)->m;
        }
        if (p->reuse) {
            /* Copy only the object and clip positions from this submission.
             * All texture and colour state below is still taken live. */
            memcpy(v,v-p->reuse,offsetof(G3dVertex,s));
        } else {
            const fx32 x=p->x, y=p->y, z=p->z;
            v->ox=x; v->oy=y; v->oz=z;
            v->x=ctr_mesh_dot(c,x,y,z);
            v->y=ctr_mesh_dot(c+1,x,y,z);
            v->z=ctr_mesh_dot(c+2,x,y,z);
            v->w=ctr_mesh_dot(c+3,x,y,z);
        }
        s32 s=p->flags&CTR_MESH_ST ? p->s : gx->cs;
        s32 t=p->flags&CTR_MESH_ST ? p->t : gx->ct;
        if (gx->teximage>>30==1) {
            const fx32 *u=gx->mtx.tex.m;
            v->s=(s32)(((s64)s*u[0]+(s64)t*u[4]+u[8]+u[12])>>12);
            v->t=(s32)(((s64)s*u[1]+(s64)t*u[5]+u[9]+u[13])>>12);
        } else { v->s=s; v->t=t; }
        /* The little-endian point packs RGB and flags into one word.
         * The live vertex keeps RGB and the current projection instead. */
        u32 attr;
        memcpy(&attr,&p->r,sizeof attr);
        attr=(p->flags&CTR_MESH_RGB ? attr&0xffffffu : inherited) |
             ((u32)perspective<<24);
        memcpy(&v->r,&attr,sizeof attr);
        if (p->flags&CTR_MESH_END) {
            /* BEGIN and END are the only accepted consumers of the
             * geometry cursor. Keep the per-vertex loop free of updates. */
            g->n_verts=(u32)(v-g->verts)+1;
            gx->batch_count=g->n_verts-gx->batch_first;
            g3d_gx_exec(gx,0x41,NULL);
        }
    }
    if (physical!=slot) {
        ctr_mesh_restore(gx,m,slot);
        gx->mtx.clip=clips[slot-1];
        gx->mtx.clip_dirty=0;
    }
#ifdef CTR_JOINT
    if (record) ctr_joint_record(m,joint_base,&entry,clips);
#endif
}

#include "system/fifo/lit.inc"

static inline void ctr_mesh_finish(G3dGx *gx,const CtrMesh *m,u32 commands)
{
    const CtrPoint *p=m->points+m->count-1;
    gx->cx=p->x; gx->cy=p->y; gx->cz=p->z;
    if (p->flags&CTR_MESH_ST) { gx->cs=p->s; gx->ct=p->t; }
    if (p->flags&(CTR_MESH_RGB|CTR_MESH_NORMAL)) { gx->cr=p->r; gx->cg=p->g; gx->cb=p->b; }
    gx->commands=commands+m->commands;
    for (u32 j=0;j<6;j++) gx->vtx_cmd_count[j]+=m->op_count[j];
    g_hw.vtx_adjusted=gx->out->n_verts;
#ifdef __3DS__
    if (ctr_collect) { ++ctr_mesh_lists; ctr_mesh_points+=m->count; }
#else
    ++ctr_mesh_hits;
#endif
}

static int ctr_mesh_submit(const u32 *words,u32 count)
{
    G3dGx *gx=&g_hw.gx;
    G3dGeom *g=gx->out;
    if (!g || gx->batch_open || g_hw.viewport!=FULL_VIEWPORT ||
        g_hw.vtx_adjusted!=g->n_verts) return 0;
    CtrMesh *m=ctr_mesh_lookup(words,count);
    if (!m || m->count>g->cap_verts-g->n_verts ||
        (m->scaled && gx->mtx.mode!=G3D_MTX_MODE_POSITION &&
                      gx->mtx.mode!=G3D_MTX_MODE_POSVEC)) return 0;
    const int mixed=m->points[m->count-1].flags&CTR_MESH_MIXED;
    if (mixed && G3D_ATTR_LIGHTS(gx->poly_attr_pending)) return 0;
    const u32 commands=gx->commands;
    const u32 inherited=gx->cr|((u32)gx->cg<<8)|((u32)gx->cb<<16);
    if (m->lighting) {
        const u32 mask=G3D_ATTR_LIGHTS(gx->poly_attr_pending);
        if (!mask) return 0;
        ctr_lit_submit(gx,m,mask);
    } else
#ifdef CTR_SKIN
    if (!ctr_skin_defer(gx,m))
#endif
#ifdef CTR_SCENERY
    if (!ctr_baked_submit(gx,m))
#endif
    {
        G3dVertex *cache=ctr_mesh_pose(m,gx,inherited);
        if (cache && m->ready) {
            ctr_mesh_replay(gx,m);
        } else {
            const u32 base=g->n_verts;
            ctr_mesh_transform(gx,m,inherited);
            if (cache) {
                memcpy(cache,g->verts+base,m->count*sizeof(*cache));
                m->ready=1;
            }
        }
    }
    if (mixed) g3d_gx_exec(gx,0x21,&m->points[m->count-1].normal);
    ctr_mesh_finish(gx,m,commands);
    return 1;
}
