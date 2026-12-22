/* Included in hw3d.c after the GX texture resolver. Both eyes share the
 * same clip positions. The PICA vertex program applies eye separation. */
#include "pica/pica.h"
#include "telemetry.h"
#include "system/tempo.h"
#include "pica/battler.inc"
#include "wide/effects.inc"
#include "pica/cull.inc"
#include "pica/light.inc"
#include "pica/field_fx.inc"
#include "pica/bump.inc"
#ifdef __3DS__
#define CTR_LATE
#endif
#include "pica/mesh_stage.inc"
/* The FIFO implementation is inserted later in the same translation unit. */
#if defined(__3DS__) && !defined(CTR_MESH_REFERENCE) && !defined(BLACK3DS_EXPERIMENTAL_PACKED)
#define CTR_SKIN
#define CTR_JOINT
#define CTR_RIGID
#include "pica/deferred.inc"
#include "pica/strip.inc"
#ifndef CTR_SCENERY_REFERENCE
#define CTR_SCENERY
#include "system/fifo/scenery.h"
#endif
static void ctr_rigid_invalidate(void);
static void ctr_rigid_reset(void);
static int ctr_rigid_begin(unsigned polys);
static unsigned ctr_rigid_floor(void);
static int ctr_rigid_stage(const G3dGeom *,u32 *,PicaVertex *,u16 *,unsigned *,
                           float,float,int,float *);
static void ctr_skin_materialize(void);
static void ctr_skin_invalidate(void);
static void ctr_skin_begin_swap(void);
static void ctr_skin_reset(void);
static void ctr_skin_finish(int);
static u32 ctr_skin_opaque_prefix(void);
static int ctr_skin_stage(PicaVertex *,u16 *,unsigned *,unsigned *,unsigned *);
static int ctr_joint_begin(void);
static int ctr_joint_stage(const G3dGeom *,u32 *,PicaVertex *,u16 *,unsigned *,unsigned *,float,float);
static int ctr_joint_bind(int);
#else
void ctr_prism_geom_stats(unsigned *hits,unsigned *tests) { *hits=*tests=0; }
unsigned ctr_prism_skin_faces(void) { return 0; }
#endif
/* Staging a swap resolves every mutable texture and copies every vertex
 * immediately. Draw only when a display or a VRAM capture consumes it. */
static int pica_pending;
static unsigned pica_count;
static int menu_cutout;
int ctr_menu_scene(unsigned *used)
{
    /* A later DS capture may still request the uncomposited frame. Leave
     * pica_pending intact just as the feedback renderer does. */
    if (pica_pending!=1 || !menu_cutout || !pica_count) return 0;
    *used=pica_count;
    return 1;
}
int ctr_scene_wide(void) { return pica_pending>1; }
int ctr_scene_direct(unsigned backdrop, const PicaTileLayer *hud, const PicaTileLayer *rear,
                     unsigned alpha, int shade, const PicaBattle *battle,unsigned master)
{
#ifdef CTR_LATE
    /* A solid master fade never fetches geometry. Keep its raw snapshot
     * available if the game later requests a capture before another swap. */
    if (pica_pending>1 && (master&31)!=16) {
#ifdef CTR_RIGID
        ctr_defer_finish();
#endif
        if (ctr_late.n) ctr_late_finish();
    }
#endif
    return pica_pending>1 ? pica_direct(pica_count,pica_pending-1,backdrop,hud,rear,alpha,shade,battle,master) : 0;
}
/* Leave the raw scene pending. If a later DS operation wants its unblended
 * pixels before a swap, g3d_hw_frame() can still materialize them. */
int ctr_scene_feedback(const PicaTileLayer *overlay, unsigned back,
                       unsigned weight, unsigned char *bank)
{
#ifdef CTR_LATE
    if (pica_pending==1 && ctr_late.n) ctr_late_finish();
#endif
    return pica_pending==1 && pica_feedback(pica_count,overlay,back,weight,bank);
}
#include "pica/haze.inc"

static inline int pica_stage(G3dTarget *t, unsigned cc, unsigned cd, unsigned d3, int views, int pack)
{
#ifdef CTR_LATE
    ctr_late_clear();
#endif
    const G3dGeom *g = &g_hw.geom;
#ifdef CTR_OBJECT
    ctr_object.allow=0;
    const int empty=!g->n_polys && !ctr_object.n;
#else
    const int empty=!g->n_polys;
#endif
    /* An empty wide scene is a move's picture on its own. */
    if ((empty && !views) || g->n_polys>PICA_POLYS ||
        (d3 & 0x4000) || cd != 32767 ||
        (t->width!=256 && t->width!=320) || t->height!=192 ||
        /* A capture consumes the 256-wide readback, even on a skipped
         * presentation. The DS compositor still owns blending and VRAM. */
        (t->width!=256 && (bw_io_read32(G2D_HW_DISPCAPCNT)&0x80000000u))) return 0;
    unsigned clear = ((unsigned)c5to8(cc)<<24) | (c5to8(cc>>5)<<16)
                   | (c5to8(cc>>10)<<8) | ((cc>>16 & 31)*255/31);
    PicaVertex *buffer = pica_begin(t->width,clear,t->alpha_ref*255/31,views==2);
    if (!buffer) return 0;
    PicaPacked *packed=pack ? pica_packed_buffer() : NULL;
    const CtrSun sun=ctr_sun_begin(views,g_hw.gx.mtx.proj.m);
    const CtrFieldFx fx=ctr_field_fx_begin(views);
    const CtrFieldSun *field=ctr_field_sun();
    const int effects=views && field && field->outdoor && (ctr_water || ctr_bump_mode || sun.diorama);
    CtrPackRange range={0};
    if (views) {
        float plane,strength,lo,hi,pivot;
        ctr_projection_params(&plane,&strength);
        ctr_projection_bounds(&lo,&hi,&pivot);
        pica_projection(plane,strength,lo,hi,pivot);
        /* Billboards use the floating point program's per-cell X offset.
         * Never flatten them to the compact stream's on/off stereo bit. */
        int shifted=ctr_battler_begin(g,plane,strength,lo,hi,pivot);
        if (shifted && packed) return -1;
#ifdef CTR_MONO_STREAM
        if (!shifted && views==1 && t->width==320 && !packed) pica_mono_begin();
#endif
    }
#ifdef CTR_OBJECT
    /* Effects that edit vertices, and any list the GPU cannot take, turn
     * the frame's reserved scenery back into ordinary geometry here. */
    const int scenic=views && !packed && t->width==320 && !sun.level && !sun.haze_scale &&
        !fx.active && !effects && !ctr_bump_mode && !ctr_water && pica_skin_available();
    pica_object_begin();
    if (ctr_object.n && (!scenic || !ctr_object_stage(&g_hw.geom))) {
        pica_object_cancel();
        ctr_object_insert(&g_hw.geom);
        if (g->n_polys>PICA_POLYS) return 0;
    }
#endif
    /* One-based slots, valid only within the current material batch.
     * An input vertex shared with a different texture, alpha or toon
     * setting must be converted again. Unusually large input streams
     * still have a four-corners-per-polygon bound on output. */
    static u16 remap[PICA_CORNERS];
    const unsigned limit=g->n_verts<PICA_CORNERS ? g->n_verts : PICA_CORNERS;
    memset(remap,0,limit*sizeof(*remap));
    u16 *elements=pica_begin_indices();
#if defined(CTR_QUAD_STREAM) && defined(CTR_RIGID)
    const int combat=views && !packed && ctr_battler_ready && CTR_TEMPO_ACTIVE;
    if (combat) elements=pica_battle_indices(elements,g->n_polys);
    ctr_battle_vertices_begin(combat,buffer);
#endif
#ifdef CTR_QUAD_STREAM
    if (CTR_SPRINT_ACTIVE) ctr_quad_stage(buffer,elements);
    else ctr_sprint_quads.buffer=NULL;
#endif
    unsigned end=0, used=0, first_poly=0, floor_end=0;
#ifdef CTR_SKIN
    const int resident=ctr_rigid_begin(g->n_polys);
    const int joints=ctr_joint_begin() && views && !packed && t->width==320;
    if (!ctr_skin_stage(buffer,elements,&used,&end,&first_poly)) return 0;
#endif
#if defined(CTR_QUAD_STREAM) && defined(CTR_RIGID)
    const int move_bodies=views && !packed && CTR_TEMPO_ACTIVE && pica_rigid_available();
    /* A rejected joint run can have emitted speculative indices before
     * the first split face. Restore them even on a retained cell hit. */
    ctr_sprint_quads.refresh_indices=joints;
    ctr_defer_begin(t,g,buffer,ctr_late_skip && views==2 && !combat && !packed &&
                    !first_poly && CTR_SPRINT_ACTIVE && bw_overlay_is_loaded(21));
    unsigned moved=0,body_draws=0;
#endif
    /* Resident scenery lives in the last slots and outlasts the frame, so
     * extra corners must stop before it, not at the end of the buffer. */
#ifdef CTR_RIGID
    const unsigned haze_end=ctr_rigid_floor();
#else
    const unsigned haze_end=PICA_CORNERS;
#endif
    menu_cutout=!views && !packed && !first_poly && t->width==256 &&
                (!(clear&255) || (clear&255)==255);
    for (u32 i=first_poly; i<g->n_polys;) {
        const G3dPoly p=g->polys[i];
        u32 a=p.attr?p.attr:0x001f00c0, alpha=G3D_ATTR_ALPHA(a);
        if (p.count<3 || p.count>4 || !alpha || !(a&0xc0) || G3D_ATTR_MODE(a)==3) { i++; continue; }
#ifdef CTR_RIGID
        if ((p.teximage&0xfff00000u)==0x2cf00000u && views && !packed &&
            alpha==31 && (d3&1) && bw_overlay_is_loaded(48) && ctr_strip_empty(g,&p)) {
            ++i;
            continue;
        }
#endif
        const G3dTexture *tex=lookup(NULL,i);
        /* A3I5/A5I3 and fractional polygon opacity need the original
         * per-pixel six-bit GX blend. Only draw binary cutouts directly. */
        if (menu_cutout) {
            unsigned fmt=(p.teximage>>26)&7;
            if (alpha!=31 || (tex && (fmt==1 || fmt==6))) menu_cutout=0;
        }
        float du=tex && !packed ? 1.f/(16*tex->width) : 0;
        float dv=tex && !packed ? 1.f/(16*tex->height) : 0;
        const unsigned start=end, fx_first=used;
        unsigned base=used;
        const u8 *table=G3D_ATTR_MODE(a)==2 && !t->highlight ? t->toon : NULL;
        const unsigned projection=g->verts[g->idx[p.first]].ctr_perspective;
        const int crop=t->width==320 && !projection;
        const int band=views && tex && tex->height==64 && projection==1 ?
                       (i<floor_end ? 2 : ctr_horizon_band(g,i,&floor_end)) : 0;
        const CtrBattler *actor=crop && ctr_battler_ready ? ctr_battler_find(&p) : NULL;
        const float shift=actor ? actor->shift : 0;
        u64 fx_hash=g_lookup_hash;
        const u8 *rgba=tex ? tex->rgba : NULL;
        if (tex && fx.active && !crop && projection!=2) rgba=ctr_field_fx_texture(&fx,&p,tex,&fx_hash);
        const int world=tex && projection!=2 && ctr_sun_material(&sun,&p,crop);
        const int lit=world && sun.level && rgba==tex->rgba;
        const int haze=world && sun.haze_scale && (a&0x8000u);
        unsigned match=(effects || (CTR_TEMPO_ACTIVE && haze)) && !crop && projection!=2 && tex && rgba==tex->rgba &&
            tex->width<=128 && tex->height<=128 && !(a&0x4030) ?
            ctr_bump_match(tex,fx_hash) : 0;
        /* Crossed tree cards can turn exactly face-on. A lighting normal
         * is not a reliable test of distance for known scenery. Leave
         * unclassified sprites on the existing billboard exclusion. */
        const int scenery_haze=CTR_TEMPO_ACTIVE && haze && match;
        const int surface=ctr_bump_mode && world && (a&0x80cf)==0x8081 && (match&16);
        unsigned material=match&15,style=0;
        if (material==4 && ctr_water && tex->width<=64 && tex->height<=64) {
            /* 32 phases at 15 Hz. Use one phase for all tiles and eyes. */
            style=4|(((ctr_water_tick>>2)&31)<<3)|(((field->night+32)>>6)<<8);
        } else if (sun.diorama && alpha==31 && material!=4 && (material || (match&16))) {
            style=(material ? material : 5)|(((field->night+32)>>6)<<8);
        }
        unsigned bump=0;
        int light=0;
        const int simple=!lit && !haze && !surface && !shift && !table && limit==g->n_verts;
        const int plain=simple && band!=2;
#ifdef CTR_ATLAS
        /* A CPU effect or a dynamic vertex batch reads clip coordinates.
         * Only a confirmed rigid draw can rely on the shader translation. */
        if (!plain) ctr_pan_materialize(g,&p);
#endif
#ifdef CTR_RIGID
        int rigid=0,joint=0;
        float move[6];
#endif
#ifdef CTR_QUAD_STREAM
        unsigned billboard=0;
#ifdef CTR_RIGID
        /* Glow extraction inspects the actual output positions. Never
         * substitute an anchor there, or for a draw using CPU lighting. */
        ctr_battle_vertices.allow=(combat || (move_bodies && plain && used<BATTLE_POINTS)) &&
                                  (!tex || rgba==tex->rgba);
        ctr_motion.allow=move_bodies && body_draws<PICA_CELL_DRAWS &&
                         ctr_battle_vertices.allow && (plain || actor);
        ctr_motion.active=0;
#endif
        if (shift && CTR_SPRINT_ACTIVE && !lit && !haze && !surface && !table &&
            !packed && limit==g->n_verts) {
            /* A shifted battle cell can be deferred too. The shift is
             * fixed at this swap, even if the camera later moves. */
            ctr_late.active=ctr_late_skip && views && (!tex || rgba==tex->rgba);
            billboard=ctr_quad_stream(g,i,t->width==320,crop,views==2,du,dv,alpha,
                                      shift,buffer,elements,remap,&used,&end);
        }
        if (billboard) i=billboard;
        else
#endif
#ifdef CTR_RIGID
        if (resident && simple && !crop && alpha==31 && (!tex || rgba==tex->rgba) &&
            (band!=2 || CTR_TEMPO_ACTIVE) &&
            (rigid=ctr_rigid_stage(g,&i,buffer,elements,&end,du,dv,views==2,move))) {
            /* The battle floor uses T in [64,128] on a 64px texture.
             * The shader adds this exact period to 1-T/64 after any
             * integral UV scroll. Keep vertical clamping in both paths. */
            if (band==2) move[5]+=1.f;
        } else
#endif
        if (plain) {
#ifdef CTR_RIGID
            if (joints && projection==1 && alpha==31 && !band &&
                !style && !actor && (!tex || rgba==tex->rgba))
                joint=ctr_joint_stage(g,&i,buffer,elements,&used,&end,du,dv);
            if (!joint)
#endif
            {
#ifdef CTR_ATLAS
                ctr_pan_materialize(g,&p);
#endif
#ifdef CTR_LATE
                /* CPU glow extraction reads these positions during staging. */
                ctr_late.active=ctr_late_skip && views && !packed && (!tex || rgba==tex->rgba);
#endif
                unsigned deferred=0;
#if defined(CTR_RIGID) && defined(CTR_QUAD_STREAM)
                if (ctr_defer.work && ctr_late.active && !crop && !band && projection==1)
                    deferred=ctr_defer_run(g,i,du,dv,alpha,elements,&used,&end);
#endif
                i=deferred ? deferred :
                    ctr_plain_mesh(g,i,t->width==320,crop,views==2,du,dv,alpha,
                                   buffer,packed,&range,elements,remap,&used,&end);
            }
        } else do {
            const G3dPoly *poly=&g->polys[i];
            if (poly->teximage!=p.teximage || poly->pltt_base!=p.pltt_base ||
                poly->attr!=p.attr || poly->count<3 || poly->count>4 ||
                crop!=(t->width==320 && !g->verts[g->idx[poly->first]].ctr_perspective)) break;
            int next=(lit || haze || surface) ? ctr_sun_face(&sun,g,poly) : 0;
            if (surface) {
                unsigned key=next ? ctr_bump_face(&sun,g,poly) : 0;
                if (end!=start && key!=bump) break;
                bump=key;
            }
            unsigned first=used;
            if (lit || haze) {
                /* Split only the shared vertices across a lighting change.
                 * Keep the entire material in one indexed draw call. */
                if (next!=light) base=used;
                light=next;
            }
            if (haze && (light || scenery_haze) && ctr_haze_crosses(&sun,g,poly) &&
                /* Keep room for every polygon that is still to come. */
                used+2*CTR_HAZE_CUT+4*(g->n_polys-i)<=haze_end &&
                end+2*CTR_HAZE_CUT+6*(g->n_polys-i)<=PICA_VERTICES) {
                const unsigned corners=ctr_haze_stage(&sun,g,poly,buffer,packed,&range,used,du,dv,
                                                      views==2,band==2,table);
                for (unsigned j=0; j<corners; ++j) elements[end++]=used++;
            } else for (unsigned j=0; j<poly->count; ++j) {
                const unsigned idx=g->idx[poly->first+j];
                if (j==3) {
                    elements[end]=elements[end-3]; elements[end+1]=elements[end-1]; end+=2;
                }
                if (idx<limit) {
                    unsigned slot=remap[idx];
                    if (slot>base) {
                        elements[end++]=slot-1;
                        continue;
                    }
                    remap[idx]=used+1;
                }
                const G3dVertex *v=&g->verts[idx];
                elements[end++]=used;
                const u8 *rgb=table ? table+(v->r>>3)*3 : NULL;
                const unsigned stereo=views==2 && v->ctr_perspective==1 && v->w>0;
                const unsigned opacity=haze && (light || (scenery_haze && v->ctr_perspective==1 && v->w>0))
                    ? ctr_transmittance(&sun,v->w) : alpha;
                if (packed) {
                    u32 color=rgb ? rgb[0]|(rgb[1]<<8)|(rgb[2]<<16)
                                  : v->r|(v->g<<8)|(v->b<<16);
                    ctr_pack_point(packed+used++,v,color|(opacity<<24),stereo,&range);
                    if (band==2) packed[used-1].t-=64*16;
                    continue;
                }
                const float w=v->w*(1.f/4096);
                pica_store(buffer,used++,(PicaVertex){
                    v->x*(1.f/4096),v->y*(1.f/4096),((float)v->z-(float)v->w)*(1.f/8192),w,
                    v->s*du,1.f-(v->t-(band==2 ? 64*16 : 0))*dv,shift ? shift*w : stereo,
                    rgb?rgb[0]:v->r,rgb?rgb[1]:v->g,rgb?rgb[2]:v->b,opacity});
            }
            if (lit && light) ctr_sun_tint(buffer,packed,first,used,light,&sun);
            i++;
        } while (i<g->n_polys);
        if (tex && rgba!=tex->rgba && alpha==31)
            ctr_field_fx_emit(&fx,buffer,packed,fx_first,used);
        /* Keep the original projection flag while gathering quads. Only
         * the output scissor distinguishes flat actors from screen UI. */
        int layer=haze ? CTR_HAZE_BATCH : shift ? PICA_BILLBOARD : actor ? PICA_WORLD : crop;
        if (!pica_surface_batch(rgba,tex?tex->width:0,tex?tex->height:0,
                        fx_hash,(p.teximage>>16)&(band ? 5 : 15),a,start,end-start,
                        layer,bump,style)) {
            return 0;
        }
#ifdef CTR_RIGID
        if (rigid && !pica_rigid_batch(move[0],move[1],move[2],move[3],move[4],move[5])) return 0;
        if (joint && !ctr_joint_bind(joint)) return 0;
#ifdef CTR_QUAD_STREAM
        if (ctr_motion.active) {
            if (!ctr_motion_bind(du,dv)) return 0;
            ++body_draws;
            moved+=(used-fx_first)/4;
        }
#endif
#endif
    }
    if ((range.clip>>24) || (range.tex>>16)) return -1;
#if defined(CTR_QUAD_STREAM) && defined(CTR_RIGID)
    ctr_defer_seal(g);
    if (combat) pica_battle_end(moved,ctr_battle_vertices.kept,ctr_battle_vertices.deferred,
                                 ctr_battle_vertices.prefix);
#endif
    if (ctr_collect) {
        ctr_gpu_points+=used; ctr_gpu_indices+=end;
        if (packed) ctr_gpu_packed+=used;
    }
    pica_count=used;
    pica_pending=views+1;
#ifdef CTR_OBJECT
    ctr_object.allow=scenic && pica_object_ready();
#endif
    return 1;
}

static int pica_scene(G3dTarget *t, unsigned cc, unsigned cd, unsigned d3, int views)
{
#ifdef BLACK3DS_EXPERIMENTAL_PACKED
    /* Keep small HUDs on the LCD shader. Large meshes amortize the cost
     * of binding the compact program and its per-material UV uniforms. */
    int ready=pica_stage(t,cc,cd,d3,views,g_hw.geom.n_verts>=512);
    return ready<0 ? pica_stage(t,cc,cd,d3,views,0) : ready;
#else
    const int ready=pica_stage(t,cc,cd,d3,views,0);
#ifdef CTR_ATLAS
    if (!ready) ctr_pan_materialize(&g_hw.geom,NULL);
#endif
#ifdef CTR_OBJECT
    if (!ready) ctr_object_insert(&g_hw.geom);
#endif
    return ready;
#endif
}

static void pica_resolve(G3dTarget *t)
{
    const unsigned long long started=CTR_START();
    const int views=pica_pending-1;
    pica_pending=0;
#ifdef CTR_RIGID
    ctr_defer_finish();
#endif
#ifdef CTR_LATE
    if (ctr_late.n) ctr_late_finish();
#endif
    const u8 *src=pica_draw(pica_count);
    if (views) {
        if (views==2) ctr_unpack_eye(t,src+320*192*4,1);
        ctr_unpack_eye(t,src,0);
    } else {
        u32 *dst=(u32*)t->rgba;
        const u32 *pixels=(const u32*)src;
        for (unsigned i=0; i<256*192; ++i) dst[i]=__builtin_bswap32(pixels[i]);
    }
    CTR_END(METRIC_DRAW,started);
}
