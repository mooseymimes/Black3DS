/* Static field scenery drawn from object-space vertex buffers.
 *
 * An eligible list reserves its vertices, indices and polygons in the GX
 * arrays, exactly like the spans in scenery.inc, but writes none of them.
 * The swap uploads each list once and then sends a matrix and a material.
 * Everything that still needs CPU geometry (a capture, a narrow view, an
 * effect which edits vertices) first fills the reserved ranges. From there
 * the original path runs unchanged.
 *
 * The picture may differ from the CPU transform in the last bit of a
 * coordinate. Game state, GX registers and RAM counters may not. */
enum { CTR_OBJECT_SAMPLES=28 };

#ifdef __3DS__
#define CTR_OBJECT_COUNT(field,n) do { if (ctr_collect) ctr_object_stats.field+=(n); } while (0)
#else
#define CTR_OBJECT_COUNT(field,n) ((void)0)
#endif

static void ctr_object_vertices(const CtrScenery *s,G3dVertex *v)
{
    const CtrObject *o=ctr_object.item+(s-ctr_scenery.span);
    const CtrMesh *m=s->mesh;
    const fx32 *c=o->clip,*u=o->tex;
    const CtrPoint *p=m->points;
    for (u32 i=0;i<m->count;++i,++p,++v) {
        if (p->reuse) memcpy(v,v-p->reuse,offsetof(G3dVertex,s));
        else {
            const fx32 x=p->x,y=p->y,z=p->z;
            v->ox=x; v->oy=y; v->oz=z;
            v->x=ctr_mesh_dot(c,x,y,z); v->y=ctr_mesh_dot(c+1,x,y,z);
            v->z=ctr_mesh_dot(c+2,x,y,z); v->w=ctr_mesh_dot(c+3,x,y,z);
        }
        if (o->textured) {
            v->s=(s32)(((s64)p->s*u[0]+(s64)p->t*u[2]+o->origin[0])>>12);
            v->t=(s32)(((s64)p->s*u[1]+(s64)p->t*u[3]+o->origin[1])>>12);
        } else { v->s=p->s; v->t=p->t; }
        v->r=p->r; v->g=p->g; v->b=p->b;
        v->ctr_perspective=1;
    }
}

/* Turn one reservation into ordinary GX geometry. Its range holds valid
 * data for this swap, but no key from which a later swap could reuse it. */
static void ctr_object_retire(CtrScenery *s)
{
    s->object=CTR_OBJECT_OFF;
    s->generation=~0u;
    s->hidden=s->interior=s->classified=s->omitted=s->summary=0;
    s->mesh=NULL;
    --ctr_object.n;
}

/* The index stream of the reserved range, in ctr_emit_batch's order. */
static void ctr_object_indices(const CtrScenery *s,u32 *idx)
{
    const CtrMesh *m=s->mesh;
    u32 begin=0;
    for (u32 j=0;j<m->batches;++j) {
        const u32 mode=m->points[begin].mode,n=m->ends[j]-begin,quad=mode&1;
        u32 at=s->base+begin;
        begin=m->ends[j];
        if (n<3+quad) continue;
        const u32 count=mode==0 ? n/3 : mode==1 ? n/4 : mode==2 ? n-2 : (n-2)/2;
        const u32 stride=mode==0 ? 3 : mode==1 ? 4 : mode==2 ? 1 : 2;
        for (u32 k=0;k<count;++k,at+=stride,idx+=3+quad) {
            const u32 swap=quad ? 0 : (mode==2)&k;
            idx[0]=at;
            if (quad) { idx[1]=at+1; idx[2]=at+2+(mode==3); idx[3]=at+3-(mode==3); }
            else { idx[1]=at+1+swap; idx[2]=at+2-swap; }
        }
    }
}

static void ctr_object_materialize(CtrScenery *s)
{
    ctr_object_vertices(s,g_hw.geom.verts+s->base);
    ctr_object_indices(s,g_hw.geom.idx+s->idx);
    ctr_scenery_emit(s,&g_hw.geom);
    CTR_OBJECT_COUNT(restored,s->count);
    ctr_object_retire(s);
}

/* New light colours belong to the next submission only. Finish earlier
 * placements of the same list while their colours still exist. */
static void ctr_object_relight(const CtrMesh *m)
{
    if (!ctr_object.n) return;
    for (u32 i=0;i<ctr_scenery.n;++i)
        if (ctr_scenery.span[i].object && ctr_scenery.span[i].mesh==m)
            ctr_object_materialize(ctr_scenery.span+i);
}

/* Sorting has compacted the polygon array, so the reserved descriptors
 * are gone. Scenery is opaque: put it ahead of everything that remains. */
static void ctr_object_insert(G3dGeom *g)
{
    u32 total=0;
    if (!ctr_object.n) return;
    for (u32 i=0;i<ctr_scenery.n;++i)
        if (ctr_scenery.span[i].object) total+=ctr_scenery.span[i].polys;
    memmove(g->polys+total,g->polys,g->n_polys*sizeof(G3dPoly));
    g->n_polys+=total;
    u32 at=0;
    for (u32 i=0;i<ctr_scenery.n;++i) {
        CtrScenery *s=ctr_scenery.span+i;
        if (!s->object) continue;
        const u32 polys=s->polys;
        s->first=at;
        ctr_object_materialize(s);
        at+=polys;
    }
}

/* One box against the widest frustum either eye can use. The limits are
 * those of ctr_outside(). A plane rejects only a box wholly behind it. */
static int ctr_object_outside(const CtrMesh *m,const float *r)
{
    static const struct { float x,y,z,w; } plane[]={
        {1,0,0,1.29f},{-1,0,0,1.29f},{0,1,0,1.02f},{0,-1,0,1.02f},
        {0,0,1,1},{0,0,-1,0}};
    float mid[3],half[3];
    for (unsigned k=0;k<3;++k) {
        mid[k]=.5f*(m->lo[k]+m->hi[k]);
        half[k]=.5f*(m->hi[k]-m->lo[k]);
    }
    for (unsigned i=0;i<sizeof plane/sizeof *plane;++i) {
        float c[4];
        for (unsigned k=0;k<4;++k)
            c[k]=plane[i].x*r[k]+plane[i].y*r[4+k]+plane[i].z*r[8+k]+plane[i].w*r[12+k];
        float d=c[3]+.05f;
        for (unsigned k=0;k<3;++k) d+=c[k]*mid[k]+__builtin_fabsf(c[k])*half[k];
        if (d<0) return 1;
    }
    return 0;
}

/* Rows for the vertex program: X, Y, (Z-W)/2 and W per 16-bit unit. Kept
 * with the view statistics while neither the list nor its matrix moves. */
static void ctr_object_place(CtrObject *o)
{
    if (o->placed) return;
    const float unit=1.f/(4096.f*4096.f),move=1.f/4096;
    const fx32 *c=o->clip;
    float *row=o->row;
    for (unsigned k=0;k<4;++k,c+=4) {
        const float f=k==3 ? move : unit;
        row[k]=c[0]*f; row[4+k]=c[1]*f;
        row[8+k]=((float)c[2]-(float)c[3])*f*.5f;
        row[12+k]=c[3]*f;
    }
    o->outside=ctr_object_outside(o->mesh,row);
    o->placed=1;
}

/* The wide decision and the focal plane come from a sample of the list.
 * Each sampled vertex stands for its neighbours in the stream. A list out
 * of view can only prove a margin, and needs few. */
static void ctr_object_measure(CtrScenery *s)
{
    CtrObject *o=ctr_object.item+(s-ctr_scenery.span);
    const CtrMesh *m=s->mesh;
    if (!o->viewed) {
        ctr_object_place(o);
        const u32 most=o->outside ? 4 : CTR_OBJECT_SAMPLES,step=(m->count+most-1)/most;
        G3dVertex v[CTR_OBJECT_SAMPLES];
        u32 n=0;
        for (u32 i=step/2;i<m->count && n<most;i+=step,++n) {
            const CtrPoint *p=m->points+i;
            v[n].x=ctr_mesh_dot(o->clip,p->x,p->y,p->z);
            v[n].y=ctr_mesh_dot(o->clip+1,p->x,p->y,p->z);
            v[n].z=ctr_mesh_dot(o->clip+2,p->x,p->y,p->z);
            v[n].w=ctr_mesh_dot(o->clip+3,p->x,p->y,p->z);
            v[n].ctr_perspective=1;
        }
        o->view=ctr_view_measure(v,n);
        o->view.n*=step; o->view.sum*=step;
        o->view.center_n*=step; o->view.center_sum*=step;
        o->viewed=1;
    }
    s->view=o->view;
    s->measured=1;
}

/* A sample can miss the only corner beyond a margin. Before giving up the
 * wide view, measure every vertex as the original pass does. */
static void ctr_object_measure_all(void)
{
    static G3dVertex v[64];
    for (u32 i=0;i<ctr_scenery.n;++i) {
        CtrScenery *s=ctr_scenery.span+i;
        if (!s->object) continue;
        const fx32 *c=ctr_object.item[i].clip;
        CtrViewStats all={.closest=0x7fffffff};
        for (u32 j=0;j<s->count;) {
            u32 n=0;
            for (;n<64 && j<s->count;++n,++j) {
                const CtrPoint *p=s->mesh->points+j;
                v[n].x=ctr_mesh_dot(c,p->x,p->y,p->z);
                v[n].y=ctr_mesh_dot(c+1,p->x,p->y,p->z);
                v[n].z=ctr_mesh_dot(c+2,p->x,p->y,p->z);
                v[n].w=ctr_mesh_dot(c+3,p->x,p->y,p->z);
                v[n].ctr_perspective=1;
            }
            const CtrViewStats part=ctr_view_measure(v,n);
            ctr_view_add(&all,&part);
        }
        s->view=all;
    }
}

static int ctr_object_rejected(unsigned why,u32 points)
{
#ifdef __3DS__
    if (ctr_collect) { ctr_object_stats.reject[why]+=points; }
#else
    (void)why; (void)points;
#endif
    return 0;
}

static int ctr_object_submit(G3dGx *gx,CtrMesh *m)
{
    G3dGeom *g=gx->out;
    const u32 attr=gx->poly_attr_pending;
    if (g!=&g_hw.geom || !pica_object_mode) return 0;
    if (!m->object) return ctr_object_rejected(CTR_REJECT_SHAPE,m->count);
    if (!ctr_object.allow) return ctr_object_rejected(CTR_REJECT_VIEW,m->count);
    /* The gate's animated strips and both battle views stay as they are. */
    if (!bw_overlay_is_loaded(21) || bw_overlay_is_loaded(48) ||
        (bw_overlay_is_loaded(93) && bw_overlay_is_loaded(94)))
        return ctr_object_rejected(CTR_REJECT_SCENE,m->count);
    const G3dPoly material={0,3,attr,gx->teximage,gx->pltt_base};
    if (G3D_ATTR_ALPHA(attr)!=31 || G3D_ATTR_MODE(attr)>1 || (attr&(1u<<14)) || !(attr&0xc0) ||
        gx->teximage>>31 || ctr_translucent(&material) ||
        /* Rotated texture coordinates would need a full matrix. */
        (gx->teximage>>30==1 && (gx->mtx.tex.m[1]|gx->mtx.tex.m[4])))
        return ctr_object_rejected(CTR_REJECT_MATERIAL,m->count);
    if (!(gx->mtx.proj.m[3]|gx->mtx.proj.m[7]|gx->mtx.proj.m[11]))
        return ctr_object_rejected(CTR_REJECT_VIEW,m->count);
    /* A list relit on every swap would upload its colours every time. */
    if (m->lighting && m->lighting->restless>=3 && ctr_object.swap-m->lighting->changed<30)
        return ctr_object_rejected(CTR_REJECT_LIGHT,m->count);
    if (ctr_scenery.n==CTR_SCENERY_SPANS || m->count>g->cap_verts-g->n_verts ||
        m->polygons>g->cap_polys-g->n_polys || m->elements>g->cap_idx-g->n_idx)
        return ctr_object_rejected(CTR_REJECT_SPACE,m->count);

    const u32 i=ctr_scenery.n++;
    CtrScenery *s=ctr_scenery.span+i;
    CtrObject *o=ctr_object.item+i;
    memset(s,0,sizeof *s);
    s->object=CTR_OBJECT_LIVE;
    s->mesh=m;
    s->generation=~0u;
    s->base=g->n_verts; s->count=m->count;
    s->first=g->n_polys; s->polys=m->polygons;
    s->idx=g->n_idx; s->indices=m->elements;
    s->attr=attr; s->texture=gx->teximage; s->palette=gx->pltt_base;
    /* The sorter drops a hidden list in one step. */
    s->hidden=s->omitted=1;
    /* A list with one matrix restores it before its first vertex. That is
     * also the state it leaves behind. */
    if (m->slots) ctr_mesh_restore(gx,m,m->points->slot);
    const fx32 *c=g3d_mtx_stack_clip(&gx->mtx)->m;
    if (o->mesh!=m || o->arena!=ctr_object.arena || memcmp(o->clip,c,sizeof o->clip)) {
        o->mesh=m;
        o->arena=ctr_object.arena;
        o->placed=o->viewed=0;
        memcpy(o->clip,c,sizeof o->clip);
    }
    o->textured=gx->teximage>>30==1;
    if (o->textured) {
        const fx32 *u=gx->mtx.tex.m;
        o->tex[0]=u[0]; o->tex[1]=u[1]; o->tex[2]=u[4]; o->tex[3]=u[5];
        o->origin[0]=(s64)u[8]+u[12]; o->origin[1]=(s64)u[9]+u[13];
    }
    o->colors=m->lighting ? m->lighting->colors : 0;
    ++ctr_object.n;

    g->n_verts+=m->count;
    g->n_polys+=m->polygons;
    g->n_idx+=m->elements;
    gx->poly_attr=attr;
    gx->begin_mode=m->points[m->count-1].mode;
    gx->batch_first=s->base+(m->batches>1 ? m->ends[m->batches-2] : 0);
    gx->batch_count=gx->batch_open=0;
    CTR_OBJECT_COUNT(lists,1);
    CTR_OBJECT_COUNT(points,m->count);
    return 1;
}

/* ---- swap ---- */

static void ctr_object_write(const CtrMesh *m,PicaObjectVertex *v,u16 *e,unsigned base)
{
    const CtrPoint *p=m->points;
    for (u32 i=0;i<m->count;++i,++p,++v)
        *v=(PicaObjectVertex){(short)p->x,(short)p->y,(short)p->z,1,p->s,p->t,p->r,p->g,p->b,31};
    u32 begin=0;
    for (u32 j=0;j<m->batches;++j) {
        const u32 mode=m->points[begin].mode,n=m->ends[j]-begin;
        const u32 quad=mode&1,width=3+quad;
        u32 at=base+begin;
        begin=m->ends[j];
        if (n<width) continue;
        const u32 count=mode==0 ? n/3 : mode==1 ? n/4 : mode==2 ? n-2 : (n-2)/2;
        const u32 stride=mode==0 ? 3 : mode==1 ? 4 : mode==2 ? 1 : 2;
        for (u32 k=0;k<count;++k,at+=stride) {
            if (quad) {
                const u32 swap=mode==3;
                e[0]=at; e[1]=at+1; e[2]=at+2+swap;
                e[3]=at; e[4]=at+2+swap; e[5]=at+3-swap;
                e+=6;
            } else {
                const u32 swap=(mode==2)&k;
                e[0]=at; e[1]=at+1+swap; e[2]=at+2-swap;
                e+=3;
            }
        }
    }
}

/* Send every reserved list, or none. A partial failure returns the frame
 * to CPU geometry before any ordinary polygon has been staged. */
static int ctr_object_stage(G3dGeom *g)
{
    for (u32 i=0;i<ctr_scenery.n;++i) {
        CtrScenery *s=ctr_scenery.span+i;
        if (!s->object) continue;
        CtrObject *o=ctr_object.item+i;
        const CtrMesh *m=s->mesh;
        ctr_object_place(o);
        if (o->outside) {
            CTR_OBJECT_COUNT(hidden,m->count);
            continue;
        }
        float *row=o->row;
        /* The resolver reads a polygon record. One free entry is certain:
         * this list's own descriptors were removed by the sorter. */
        g->polys[g->n_polys]=(G3dPoly){0,3,s->attr,s->texture,s->palette};
        const G3dTexture *tex=lookup(NULL,g->n_polys);
        const u64 hash=g_lookup_hash;
        const float du=tex ? 1.f/(16*tex->width) : 0,dv=tex ? 1.f/(16*tex->height) : 0;
        if (o->textured) {
            const float t=1.f/4096;
            row[16]=o->tex[0]*t*du; row[17]=-(o->tex[3]*t*dv);
            /* Remove whole periods, so a long scroll keeps its precision. */
            const unsigned wrap=(s->texture>>16)&15;
            s64 a=o->origin[0]>>12,b=o->origin[1]>>12;
            if (tex && (wrap&1)) a&=32*tex->width-1;
            if (tex && (wrap&2)) b&=32*tex->height-1;
            row[18]=(float)a*du; row[19]=1.f-(float)b*dv;
        } else {
            row[16]=du; row[17]=-dv; row[18]=0; row[19]=1;
        }
        const u32 triangles=m->triangles;
        PicaObjectVertex *v;
        u16 *e;
        unsigned base;
        const int slot=pica_object_mesh(m,ctr_object.arena,o->colors,m->count,3*triangles,&v,&e,&base);
        if (slot<0) return 0;
        if (v) {
            ctr_object_write(m,v,e,base);
            pica_object_flush(slot);
            CTR_OBJECT_COUNT(uploaded,m->count);
        }
        if (!pica_object_batch(slot,tex ? tex->rgba : NULL,tex ? tex->width : 0,tex ? tex->height : 0,
                               hash,(s->texture>>16)&15,s->attr,row)) return 0;
        CTR_OBJECT_COUNT(drawn,m->count);
    }
    return 1;
}
