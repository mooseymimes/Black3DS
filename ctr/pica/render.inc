/* Included from entry.c so libctru sees its normal alignment and enum ABI. */
#include <citro3d.h>
#include "pica.h"
#include "field_sun.h"
#include "relief.inc"
#include "clip.shbin.h"
#include "system/summit.h"
#include "system/tempo.h"
extern void C3Di_RenderQueueWaitDone(void) __attribute__((weak));
extern int bw_overlay_is_loaded(unsigned id);
#include "telemetry.h"
enum { CACHE_SIZE = 384 };
typedef struct {
    C3D_Tex tex;
    u64 hash;
    unsigned epoch,variant;
} CachedTexture;
static CachedTexture cache[CACHE_SIZE];
static unsigned epoch;
static unsigned ctr_relief_light,ctr_relief_full,ctr_water_draws,ctr_toy_draws;
/* libctru's texture unit 1 requires a valid descriptor even when TEV
 * doesn't read it. Avoid retaining a pointer to an evicted normal map. */
static C3D_Tex neutral_map;
static C3D_RenderTarget *target[3];
static int eye_uniform, limits_uniform, perspective_depth;
typedef struct {
    C3D_Tex *tex;
    C3D_Tex *normal;
    u32 key;
    u32 attr;
    u16 first, count;
    u16 wrap, cropped;
} PicaBatch;
typedef struct {
    unsigned width, height, clear, alpha, n, used, indices, haze;
    float focus, gain, lo, hi, pivot;
    int project, packed, strip;
    PicaBatch batch[PICA_POLYS];
} PicaFrame;
static PicaFrame scene, previous;
void pica_haze_color(unsigned color) { scene.haze=color; }
static PicaVertex saved[2048];
static u16 saved_indices[4096];
static int can_reuse;
static u16 cache_hint[512];
#include "upload.inc"
#include "bindings.inc"
static PicaVertex *vertices;
static u16 *indices;
static u32 *readback;
static DVLB_s *dvlb;
static shaderProgram_s shader;
#ifdef CTR_MONO_STREAM
/* The program stays bound. Only the UV attribute length and stride
 * change during a wide single-eye world pass. Keep the original
 * descriptors for the HUD, LCD, capture and stereo draws that follow. */
int pica_mono_stream;
static struct {
    int flag,ready;
    C3D_AttrInfo attributes,regular;
    C3D_BufInfo buffers,regular_buffers;
} mono_stream;

static void mono_init(void)
{
    mono_stream.flag=shaderInstanceGetUniformLocation(shader.vertexShader,"mono");
    if (mono_stream.flag<0x68 || mono_stream.flag>=0x78) return;
    C3D_BoolUnifSet(GPU_VERTEX_SHADER,mono_stream.flag,false);
    if (!access("fullverts",R_OK)) return;
    mono_stream.regular=*C3D_GetAttrInfo();
    mono_stream.regular_buffers=*C3D_GetBufInfo();
    C3D_AttrInfo *a=&mono_stream.attributes;
    AttrInfo_Init(a);
    if (AttrInfo_AddLoader(a,0,GPU_FLOAT,4)<0 ||
        AttrInfo_AddLoader(a,1,GPU_FLOAT,2)<0 ||
        AttrInfo_AddLoader(a,2,GPU_UNSIGNED_BYTE,4)<0) return;
    BufInfo_Init(&mono_stream.buffers);
    mono_stream.ready=BufInfo_Add(&mono_stream.buffers,vertices,sizeof(PicaMonoVertex),3,0x210)>=0;
}

void pica_mono_begin(void)
{
    pica_mono_stream=mono_stream.ready && scene.width==320 && scene.height==192 &&
                     scene.project && !scene.packed;
}

static void mono_bind(int enabled)
{
    C3D_BoolUnifSet(GPU_VERTEX_SHADER,mono_stream.flag,enabled);
    C3D_SetAttrInfo(enabled ? &mono_stream.attributes : &mono_stream.regular);
    C3D_SetBufInfo(enabled ? &mono_stream.buffers : &mono_stream.regular_buffers);
}
#endif
static struct {
    shaderProgram_s program;
    DVLB_s *code;
    C3D_AttrInfo attributes, regular;
    C3D_BufInfo buffers, regular_buffers;
    int eye, limits, texscale, enabled;
} compact;
static int gpu_status;
static void feedback_close(void);

/* Only object-space draws need a pose. Keep it separate from the ordinary
 * batch descriptors and the byte-comparable readback cache. */
enum { SKIN_SLOTS=27, SKIN_MATRICES=128, SKIN_DRAWS=24 };
typedef struct {
    unsigned batch, first, count;
    int depth;
} SkinDraw;
static struct {
    int flag, wide, pose, depth, ready;
    unsigned draws, matrices, vertices, indices;
    SkinDraw draw[SKIN_DRAWS];
    C3D_FVec rows[3*SKIN_MATRICES];
} skin;

/* Preserve the original list budget when actors also use translations. */
enum { RIGID_DRAWS=48+PICA_CELL_DRAWS };
static struct {
    int uniform,tex_offset;
    unsigned draws;
    unsigned batch[RIGID_DRAWS];
    C3D_FVec offset[RIGID_DRAWS],scroll[RIGID_DRAWS];
    unsigned scrolling;
} rigid;

#include "object_state.inc"
#include "battle_stage.inc"
#include "loose.inc"

static int pica_mesh_enabled(void)
{
    static int enabled=-1;
    if (enabled<0) enabled=access("cpumesh",R_OK)!=0 && access("software",R_OK)!=0;
    return enabled;
}

int pica_skin_available(void)
{
#ifdef BLACK3DS_EXPERIMENTAL_PACKED
    return 0;
#else
    /* The FIFO can ask before the first swap creates the GPU program. */
    return pica_mesh_enabled() && (!gpu_status || (gpu_status>0 && skin.ready));
#endif
}

int pica_rigid_available(void)
{
    return gpu_status>0 && vertices && indices && !scene.packed && scene.project &&
           !skin.vertices && !skin.indices &&
           rigid.uniform>=0 && rigid.uniform<C3D_FVUNIF_COUNT && pica_mesh_enabled();
}

static void pica_close(void)
{
    feedback_close();
    if (neutral_map.data) C3D_TexDelete(&neutral_map);
    for (unsigned i=0; i<CACHE_SIZE; ++i)
        if (cache[i].epoch) C3D_TexDelete(&cache[i].tex);
    if (vertices) linearFree(vertices);
    if (readback) linearFree(readback);
    if (object.data) linearFree(object.data);
    if (compact.code) {
        shaderProgramFree(&compact.program);
        DVLB_Free(compact.code);
    }
    if (dvlb) {
        shaderProgramFree(&shader);
        DVLB_Free(dvlb);
    }
    C3D_Fini();
}

/* Keep the second program out of hardware builds. The first capture
 * stalled on an Old 3DS after switching vertex layouts, even though
 * Azahar completed the same transfer. */
#ifdef BLACK3DS_EXPERIMENTAL_PACKED
static void packed_init(void)
{
    if (!access("floatverts",R_OK)) return;
    compact.code=DVLB_ParseFile((u32*)packed_shbin,sizeof packed_shbin);
    if (!compact.code) return;
    shaderProgramInit(&compact.program);
    if (R_FAILED(shaderProgramSetVsh(&compact.program,&compact.code->DVLE[0]))) return;
    compact.eye=shaderInstanceGetUniformLocation(compact.program.vertexShader,"eye");
    compact.texscale=shaderInstanceGetUniformLocation(compact.program.vertexShader,"texscale");
    compact.limits=shaderInstanceGetUniformLocation(compact.program.vertexShader,"limits");
    if (compact.eye<0 || compact.texscale<0 || compact.limits<0) return;
    compact.regular=*C3D_GetAttrInfo();
    compact.regular_buffers=*C3D_GetBufInfo();
    C3D_AttrInfo *a=&compact.attributes;
    AttrInfo_Init(a);
    AttrInfo_AddLoader(a,0,GPU_SHORT,4);
    AttrInfo_AddLoader(a,1,GPU_SHORT,4);
    AttrInfo_AddLoader(a,2,GPU_SHORT,2);
    AttrInfo_AddLoader(a,3,GPU_UNSIGNED_BYTE,4);
    BufInfo_Init(&compact.buffers);
    if (BufInfo_Add(&compact.buffers,vertices,sizeof(PicaPacked),4,0x3210)<0) return;
    compact.enabled=1;
}
#endif

PicaPacked *pica_packed_buffer(void)
{
    scene.packed=compact.enabled;
    return scene.packed ? (PicaPacked*)vertices : NULL;
}

static void object_init(void);

static int pica_init(void)
{
    gpu_status = -1;
    if (!access("software", R_OK) || !C3D_Init(0x80000)) return 0;
    atexit(pica_close);
    dvlb = DVLB_ParseFile((u32 *)clip_shbin, sizeof clip_shbin);
    if (!dvlb) return 0;
    shaderProgramInit(&shader);
    if (R_FAILED(shaderProgramSetVsh(&shader, &dvlb->DVLE[0]))) return 0;
    C3D_BindProgram(&shader);
    eye_uniform = shaderInstanceGetUniformLocation(shader.vertexShader,"eye");
    limits_uniform = shaderInstanceGetUniformLocation(shader.vertexShader,"limits");
    perspective_depth=shaderInstanceGetUniformLocation(shader.vertexShader,"perspectiveDepth");
    if (eye_uniform<0 || limits_uniform<0 || perspective_depth<0x68 || perspective_depth>=0x78)
        return 0;
    C3D_BoolUnifSet(GPU_VERTEX_SHADER,perspective_depth,false);
    skin.flag=shaderInstanceGetUniformLocation(shader.vertexShader,"resident");
    skin.wide=shaderInstanceGetUniformLocation(shader.vertexShader,"widePose");
    skin.pose=shaderInstanceGetUniformLocation(shader.vertexShader,"pose");
    skin.depth=shaderInstanceGetUniformLocation(shader.vertexShader,"fixedDepth");
    if (skin.flag>=0x68 && skin.flag<0x78 && skin.wide>=0x68 && skin.wide<0x78) {
        C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.flag,false);
        C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.wide,false);
        skin.ready=skin.pose>=0 && skin.pose+3*SKIN_SLOTS<=C3D_FVUNIF_COUNT &&
                   skin.depth>=0 && skin.depth<C3D_FVUNIF_COUNT;
    }
    rigid.uniform=shaderInstanceGetUniformLocation(shader.vertexShader,"translation");
    rigid.tex_offset=shaderInstanceGetUniformLocation(shader.vertexShader,"texOffset");
    if (rigid.tex_offset<0 || rigid.tex_offset>=C3D_FVUNIF_COUNT) return 0;
    C3D_FVUnifSet(GPU_VERTEX_SHADER,rigid.tex_offset,0,0,0,0);
    if (rigid.uniform>=0 && rigid.uniform<C3D_FVUNIF_COUNT)
        C3D_FVUnifSet(GPU_VERTEX_SHADER,rigid.uniform,0,0,0,0);
    vertices = linearAlloc(LOOSE_START + LOOSE_CORNERS * sizeof(*vertices));
    readback = linearAlloc(320 * 384 * 4);
    if (!vertices || !readback) return 0;
    target[0] = C3D_RenderTargetCreate(256, 192, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    target[1] = C3D_RenderTargetCreate(320, 192, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    target[2] = C3D_RenderTargetCreate(320, 384, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (!target[0] || !target[1]) return 0;

    C3D_AttrInfo *a = C3D_GetAttrInfo();
    AttrInfo_Init(a);
    AttrInfo_AddLoader(a,0,GPU_FLOAT,4);
    AttrInfo_AddLoader(a,1,GPU_FLOAT,3);
    AttrInfo_AddLoader(a,2,GPU_UNSIGNED_BYTE,4);
    C3D_BufInfo *b = C3D_GetBufInfo();
    BufInfo_Init(b);
    BufInfo_Add(b,vertices,sizeof(*vertices),3,0x210);
#ifdef CTR_MONO_STREAM
    mono_init();
#endif
    object_init();
#ifdef BLACK3DS_EXPERIMENTAL_PACKED
    packed_init();
#endif
    C3D_DepthMap(true, -1.f, 0.f);
    C3D_AlphaBlend(GPU_BLEND_ADD,GPU_BLEND_ADD,GPU_SRC_ALPHA,GPU_ONE_MINUS_SRC_ALPHA,GPU_ONE,GPU_ONE_MINUS_SRC_ALPHA);
    fprintf(stderr, "PICA200 enabled, %lu KiB linear available\n", (unsigned long)linearSpaceFree()/1024);
    gpu_status = 1;
    return 1;
}

static unsigned field_clear_saved,mono_displays,mono_points,rigid_flushes,rigid_merged;

PicaVertex *pica_begin(unsigned w, unsigned clear, unsigned alpha, int stereo)
{
#ifdef CTR_MONO_STREAM
    pica_mono_stream=0;
#endif
    { extern void gx_lcd_settle(void); gx_lcd_settle(); }
    battle_discard_list();
    /* Latch the battle at staging time, even when a move hides every
     * actor and there is no battle vertex prefix to reuse. */
    loose.battle=bw_overlay_is_loaded(93) && bw_overlay_is_loaded(94);
    skin.draws=skin.matrices=skin.vertices=skin.indices=0;
    object.draws=0;
    rigid.draws=rigid.scrolling=0;
    if (gpu_status < 0 || (gpu_status == 0 && !pica_init())) return NULL;
    if (stereo && (!target[2] || w!=320)) return NULL;
    /* Zero denotes a vacant slot. Keep occupied slots distinct even
     * across an unsigned counter wrap. */
    if (!++epoch) {
        for (unsigned i=0;i<CACHE_SIZE;++i)
            if (cache[i].epoch) cache[i].epoch=1;
        epoch=2;
    }
    scene.width=w;
    scene.height=stereo ? 384 : 192;
    scene.clear=clear;
    scene.haze=0;
    scene.alpha=alpha;
    scene.n=0;
    scene.indices=0;
    indices=NULL;
    scene.project=0;
    scene.packed=0;
    scene.strip=0;
    scene.focus=scene.gain=scene.pivot=0;
    scene.lo=-.01875f;
    scene.hi=.01875f;
    return vertices;
}

/* Each quad uses at most four vertex records and six indices. The index
 * stream starts at a cache-line boundary and shares the same allocation. */
_Static_assert(PICA_CORNERS <= 65535 && !(PICA_CORNERS*sizeof(PicaVertex)%32),
               "aligned 16-bit index stream");
unsigned short *pica_begin_indices(void)
{
    indices=(u16 *)(vertices+PICA_CORNERS);
    return indices;
}

static unsigned vertex_bytes(unsigned used)
{
    return used*(scene.packed ? sizeof(PicaPacked) : pica_stride());
}

static int skin_indexed(void)
{
    return indices && !scene.packed && !scene.project && scene.width==256 &&
           scene.height==192 && pica_skin_available();
}

/* An index prefix can end inside the same cache line as a changing
 * suffix. Include that line in both flushes, only when each has data. */
static void flush_range(void *base, unsigned start, unsigned end)
{
    if (end<=start) return;
    start&=~31u;
    GSPGPU_FlushDataCache((u8*)base+start,((end+31u)&~31u)-start);
}

void pica_skin_prefix(unsigned nvertices, unsigned nindices, int changed)
{
    skin.vertices=skin.indices=0;
    if (!skin_indexed() || nvertices>PICA_CORNERS || nindices>PICA_VERTICES) return;
    skin.vertices=nvertices;
    skin.indices=nindices;
    if (changed) {
        /* A later swap may reuse the prefix without drawing this one. */
        flush_range(vertices,0,vertex_bytes(nvertices));
        flush_range(indices,0,nindices*sizeof(*indices));
    }
}

/* Resident writes survive skipped swaps. Keep byte offsets, not vertex
 * numbers, so a slider change cannot reinterpret an outstanding range.
 * Merge touching cache lines before the first draw that needs them. */
typedef struct { unsigned lo,hi; } DirtyMesh;
enum { DIRTY_LIMIT=32 };
static DirtyMesh dirty_mesh[DIRTY_LIMIT];
static unsigned dirty_count;

static void flush_meshes(void)
{
    if (ctr_collect) rigid_flushes+=dirty_count;
    for (unsigned i=0;i<dirty_count;++i)
        flush_range(vertices,dirty_mesh[i].lo,dirty_mesh[i].hi);
    dirty_count=0;
}

void pica_rigid_flush(unsigned first, unsigned count)
{
    if (!count || first>=PICA_CORNERS || count>PICA_CORNERS-first || !pica_rigid_available()) return;
    unsigned lo=vertex_bytes(first)&~31u,hi=(vertex_bytes(first+count)+31u)&~31u;
    /* Existing intervals are disjoint and non-adjacent. Combining an
     * overlapping interval cannot reach a previously rejected interval. */
    for (unsigned i=0;i<dirty_count;) {
        DirtyMesh d=dirty_mesh[i];
        if (hi<d.lo || lo>d.hi) { ++i; continue; }
        if (d.lo<lo) lo=d.lo;
        if (d.hi>hi) hi=d.hi;
        dirty_mesh[i]=dirty_mesh[--dirty_count];
        if (ctr_collect) ++rigid_merged;
    }
    if (dirty_count==DIRTY_LIMIT) flush_meshes();
    dirty_mesh[dirty_count++]=(DirtyMesh){lo,hi};
}

static void flush_geometry(unsigned used)
{
    if (rigid.draws && dirty_count) flush_meshes();
    if (ctr_collect && pica_mono_stream) {
        ++mono_displays;
        mono_points+=used;
    }
    const unsigned start=battle_flush_start(used,skin.vertices);
    flush_range(vertices,vertex_bytes(start),vertex_bytes(used));
    unsigned first=battle_elements.active ? battle_commit_indices(indices,scene.indices) : skin.indices;
    flush_range(indices,first*sizeof(*indices),scene.indices*sizeof(*indices));
    loose_prepare();
}

void pica_projection(float focus, float gain, float lo, float hi, float pivot)
{
    scene.project=1;
    scene.focus=focus;
    scene.gain=gain;
    scene.pivot=pivot;
    scene.lo=lo;
    scene.hi=hi;
}

/* Tiled RGBA8. Keep the decoded texels on the GPU across both eyes and
 * consecutive frames. Eidos changes the hash on VRAM or palette writes. */
static C3D_Tex *pica_texture(const u8 *src, unsigned w, unsigned h, u64 hash,unsigned variant)
{
    CachedTexture *slot = NULL;
    const unsigned key=ctr_bind_key(hash,variant);
    if (CTR_SUMMIT_ACTIVE) {
        CachedTexture *c=ctr_bind_find(key,hash,variant,w,h);
        if (c) { c->epoch=epoch; return &c->tex; }
        slot=ctr_bind_victim();
    } else {
        CachedTexture *last=&cache[cache_hint[key]];
        if (last->epoch && last->variant==variant && last->hash==hash && last->tex.width==w && last->tex.height==h) {
            last->epoch=epoch;
            return &last->tex;
        }
        for (unsigned i=0; i<CACHE_SIZE; ++i) {
            CachedTexture *c = &cache[i];
            if (c->epoch && c->variant==variant && c->hash == hash && c->tex.width==w && c->tex.height==h) {
                c->epoch=epoch;
                cache_hint[key]=i;
                return &c->tex;
            }
            if (c->epoch!=epoch && (!slot || c->epoch<slot->epoch)) slot=c;
        }
    }
    if (!slot) return NULL;
    /* A battle can leave almost the entire cache occupied by textures
     * that no longer belong to the field. Release old, unused uploads
     * before declining an optional normal map. Keep the current scene,
     * both recent submissions and a reserve for ordinary UI uploads. */
    if (variant==2 && linearSpaceFree()<512*1024+4*w*h) {
        for (unsigned i=0;i<CACHE_SIZE;++i) {
            CachedTexture *c=&cache[i];
            if (!c->epoch || epoch-c->epoch<=2) continue;
            ctr_bind_discard(c);
            can_reuse=0;
        }
        if (linearSpaceFree()<512*1024+4*w*h) return NULL;
    }
    /* A recycled texture can keep the same address with different data. */
    can_reuse=0;
    if (!CTR_SUMMIT_ACTIVE) cache_hint[key]=(u16)(slot-cache);
    if (slot->epoch) ctr_bind_discard(slot);
    if (!C3D_TexInit(&slot->tex,w,h,GPU_RGBA8)) {
        if (variant==2) return NULL;
        for (unsigned i=0; i<CACHE_SIZE; ++i) {
            if (cache[i].epoch && cache[i].epoch!=epoch) {
                ctr_bind_discard(&cache[i]);
            }
        }
        if (!C3D_TexInit(&slot->tex,w,h,GPU_RGBA8)) return NULL;
    }
    slot->epoch=epoch;
    slot->variant=variant;
    slot->hash=hash;
    if (CTR_SUMMIT_ACTIVE) ctr_bind_insert(slot,key);
    if (variant==2) C3D_TexSetFilter(&slot->tex,GPU_LINEAR,GPU_LINEAR);
    if (CTR_CREST_ACTIVE && !variant) {
        ctr_upload_plain(slot,src,w,h);
        return &slot->tex;
    }
    static const unsigned offset[] = {0,1,4,5,16,17,20,21};
    u32 *out = slot->tex.data;
    for (unsigned y=0; y<h; y++) {
        u32 *row = out + (y&~7u)*w + offset[y&7]*2;
        for (unsigned x=0; x<w; x+=8)
            for (unsigned k=0; k<8; ++k) {
                u32 rgba;
                if (variant) rgba=field_pixel(src,x+k,y,w,h,variant);
                else {
                    memcpy(&rgba,src,4);
                    rgba=__builtin_bswap32(rgba);
                }
                row[8*x+offset[k]]=rgba;
                src+=4;
            }
    }
    C3D_TexFlush(&slot->tex);
    return &slot->tex;
}

static GPU_TEXTURE_WRAP_PARAM pica_wrap(unsigned bits)
{
    return !(bits&1) ? GPU_CLAMP_TO_EDGE : bits&4 ? GPU_MIRRORED_REPEAT : GPU_REPEAT;
}

int pica_surface_batch(const unsigned char *rgba, unsigned tw, unsigned th, unsigned long long hash,
                       unsigned wrap, unsigned attr, unsigned first, unsigned count, int cropped,
                       unsigned bump,unsigned style)
{
    const unsigned capacity=indices ? PICA_VERTICES : PICA_CORNERS;
    if (scene.n>=PICA_POLYS || first>capacity || count>capacity-first) return 0;
    C3D_Tex *tex=rgba ? pica_texture(rgba,tw,th,hash,(style<<2)|(bump==1)) : NULL;
    if (rgba && !tex) return 0;
    /* Use the original per-eye material setup on animated strip scenes. */
    if (tw==1024 && th==16) scene.strip=1;
    if ((style&7)==4) ++ctr_water_draws;
    else if (style) ++ctr_toy_draws;
    C3D_Tex *normal=NULL;
    if (tex && bump>1) {
        if (!neutral_map.data && C3D_TexInit(&neutral_map,8,8,GPU_RGBA8)) {
            for (unsigned i=0;i<64;++i) ((u32 *)neutral_map.data)[i]=0x8080ffffu;
            C3D_TexFlush(&neutral_map);
        }
        if (neutral_map.data) normal=pica_texture(rgba,tw,th,hash,2);
        if (normal) ++ctr_relief_full;
    } else if (bump==1) ++ctr_relief_light;
    if (indices && first+count>scene.indices) scene.indices=first+count;
    scene.batch[scene.n++]=(PicaBatch){tex,normal,bump,attr,first,count,wrap,cropped};
    return 1;
}

int pica_skin_batch(const int *clips, unsigned count, int depth)
{
    const int wide=scene.project && scene.width==320 && indices &&
                   !scene.packed && pica_skin_available();
    if ((!wide && !skin_indexed()) || !scene.n || !scene.batch[scene.n-1].count ||
        !clips || !count || count>SKIN_SLOTS || skin.draws>=SKIN_DRAWS ||
        skin.matrices+count>SKIN_MATRICES ||
        (skin.draws && skin.draw[skin.draws-1].batch==scene.n-1)) return 0;
    C3D_FVec *row=skin.rows+3*skin.matrices;
    skin.draw[skin.draws++]=(SkinDraw){scene.n-1,skin.matrices,count,depth};
    skin.matrices+=count;
    for (unsigned i=0;i<count;++i,clips+=16) {
        *row++=FVec4_New(clips[0],clips[4],clips[8],clips[12]);
        *row++=FVec4_New(clips[1],clips[5],clips[9],clips[13]);
        *row++=FVec4_New(clips[3],clips[7],clips[11],clips[15]);
    }
    return 1;
}

int pica_rigid_batch(float x, float y, float z, float w, float du, float dv)
{
    if (!pica_rigid_available() || !scene.n || !scene.batch[scene.n-1].count ||
        rigid.draws>=RIGID_DRAWS || (rigid.draws && rigid.batch[rigid.draws-1]==scene.n-1))
        return 0;
    rigid.batch[rigid.draws]=scene.n-1;
    rigid.scroll[rigid.draws]=FVec4_New(du,dv,0,0);
    if (du || dv) rigid.scrolling=1;
    rigid.offset[rigid.draws++]=FVec4_New(x,y,z,w);
    return 1;
}


#include "object.inc"

/* Only queued, never-sampled textures need conversion. Unrelated raw
 * entries can survive many skipped swaps. Scan this draw list just once
 * for the pair, before waiting for command-buffer ownership on a direct
 * view. The actual linear vertex/index flush stays behind that fence. */
static void pica_prepare_textures(void)
{
    /* Field geometry keeps its original order, index storage and batch
     * boundaries. Resolve state transitions only for a consumed pair. */
    if (CTR_TEMPO_ACTIVE && scene.project && !battle_prefix.active && scene.n>1 &&
        !scene.strip)
        stereo_prepare_draw();
    if (CTR_CREST_ACTIVE && ctr_raw_count) {
        for (unsigned i=0;i<scene.n && ctr_raw_count;++i)
            if (scene.batch[i].tex) ctr_finish_raw(scene.batch[i].tex);
        object_textures();
    }
}

/* Only a direct view changes raster resolution. DS captures and feedback
 * still consume the exact game-sized projection and readback. */
static void draw_view(unsigned y, int right, unsigned width, unsigned height)
{
    /* Both eyes consume the same stream and program. Switch back only
     * after the last view, before any 2D, feedback or LCD quad. */
    if (scene.packed && !right) {
        C3D_BindProgram(&compact.program);
        C3D_SetAttrInfo(&compact.attributes);
        C3D_SetBufInfo(&compact.buffers);
    }
    int eye=scene.packed ? compact.eye : eye_uniform;
    /* The same program also draws captures, menus and flat HUD quads.
     * Keep the inexpensive flat branch as the default between views. */
    const int curved=!scene.packed && scene.project && scene.height==384;
    if (curved) C3D_BoolUnifSet(GPU_VERTEX_SHADER,perspective_depth,true);
    /* min(focus-W, focus+pivot-2W) before applying the eye sign.
     * With no pivot the second expression duplicates the first. */
    C3D_FVUnifSet(GPU_VERTEX_SHADER,scene.packed ? compact.limits : limits_uniform,
                  right ? -scene.hi : scene.lo,right ? -scene.lo : scene.hi,
                  scene.pivot ? 2.f : 1.f,scene.focus+scene.pivot);
    C3D_SetViewport(0,y,width,height);
    if (scene.project)
        C3D_FVUnifSet(GPU_VERTEX_SHADER,eye,.8f,0,scene.focus,right ? -scene.gain : scene.gain);
    else
        C3D_FVUnifSet(GPU_VERTEX_SHADER,eye,!right,right,0,0);
    object_draw();
#ifdef CTR_MONO_STREAM
    if (pica_mono_stream) mono_bind(1);
#endif
    int textured=-1, crop=-1, old_faces=-1, depth=-1, old_wrap=-1, actor=0;
    C3D_Tex *last=NULL,*normal=NULL;
    unsigned key=0, next_skin=0;
    int resident=0;
    const int wide_skin=skin.draws && scene.project && !pica_mono_stream;
    if (wide_skin) C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.wide,true);
    static const C3D_FVec zero_offset;
    const C3D_FVec *offset=&zero_offset;
    const C3D_FVec *scroll=&zero_offset;
    unsigned next_rigid=0,next_loose=0;
    int last_w=-1, last_h=-1, normal_wrap=-1;
    for (unsigned i=0;i<scene.n;++i) {
        const PicaBatch *b=&scene.batch[i];
        const StereoRaster *plan=stereo_plan ? stereo_raster+i : NULL;
        if (scene.packed) {
            int w=b->tex ? b->tex->width : 0, h=b->tex ? b->tex->height : 0;
            if (w!=last_w || h!=last_h) {
                C3D_FVUnifSet(GPU_VERTEX_SHADER,compact.texscale,
                    w ? 1.f/(16*w) : 0, h ? 1.f/(16*h) : 0, 0, 0);
                last_w=w;
                last_h=h;
            }
        }
        if (C3D_GetCmdBufUsage()>0.95f) C3D_FrameSplit(GX_CMDLIST_FLUSH);
        if (skin.draws) {
            int active=next_skin<skin.draws && skin.draw[next_skin].batch==i;
            if (active!=resident) {
                C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.flag,active);
                resident=active;
            }
            if (active) {
                const SkinDraw *d=&skin.draw[next_skin];
                if (!next_skin || d->depth!=skin.draw[next_skin-1].depth)
                    C3D_FVUnifSet(GPU_VERTEX_SHADER,skin.depth,d->depth,0,0,0);
                /* Adjacent materials often share an entire skeleton. The
                 * reserved pose registers survive ordinary draws in between. */
                const C3D_FVec *rows=skin.rows+3*d->first;
                const unsigned bytes=3*d->count*sizeof(*rows);
                if (!next_skin || skin.draw[next_skin-1].count<d->count ||
                    memcmp(rows,skin.rows+3*skin.draw[next_skin-1].first,bytes))
                    memcpy(C3D_FVUnifWritePtr(GPU_VERTEX_SHADER,skin.pose,3*d->count),
                           rows,bytes);
                ++next_skin;
            }
        }
        if (plan) {
            if (plan->changes&STEREO_SCROLL) {
                scroll=plan->slot ? rigid.scroll+plan->slot-1 : &zero_offset;
                *C3D_FVUnifWritePtr(GPU_VERTEX_SHADER,rigid.tex_offset,1)=*scroll;
            }
            if (plan->changes&STEREO_SHIFT) {
                offset=plan->slot ? rigid.offset+plan->slot-1 : &zero_offset;
                *C3D_FVUnifWritePtr(GPU_VERTEX_SHADER,rigid.uniform,1)=*offset;
            }
            /* Only coalesce repeated state in the field. Battles can
             * change billboard and depth state between adjacent cells. */
            if (!battle_prefix.active && (plan->changes&STEREO_SAME)) goto bind_diffuse;
        } else if (rigid.draws) {
            int match=next_rigid<rigid.draws && rigid.batch[next_rigid]==i;
            if (rigid.scrolling) {
                const C3D_FVec *uv=match ? &rigid.scroll[next_rigid] : &zero_offset;
                if (uv!=scroll && memcmp(uv,scroll,sizeof(*uv)))
                    *C3D_FVUnifWritePtr(GPU_VERTEX_SHADER,rigid.tex_offset,1)=*uv;
                scroll=uv;
            }
            const C3D_FVec *next=match ? &rigid.offset[next_rigid++] : &zero_offset;
            if (offset!=next && memcmp(offset,next,sizeof(*next)))
                *C3D_FVUnifWritePtr(GPU_VERTEX_SHADER,rigid.uniform,1)=*next;
            offset=next;
        }
        /* The original float program can add a per-vertex X offset
         * through eye.y. Use one constant displacement for all cells of
         * each billboard and restore perspective for the next batch. */
        if (actor!=(b->cropped==PICA_BILLBOARD)) {
            actor=!actor;
            if (curved) C3D_BoolUnifSet(GPU_VERTEX_SHADER,perspective_depth,!actor);
            if (actor) C3D_FVUnifSet(GPU_VERTEX_SHADER,eye,.8f,right ? -1.f : 1.f,0,0);
            else C3D_FVUnifSet(GPU_VERTEX_SHADER,eye,.8f,0,scene.focus,right ? -scene.gain : scene.gain);
        }
        int material=plan ? plan->material :
            (b->tex ? 1+(b->cropped==CTR_HAZE_BATCH) : 0)+(b->normal ? 2 : 0);
        if (textured!=material) {
            if (textured>=3) {
                C3D_TexEnvInit(C3D_GetTexEnv(1));
                C3D_TexEnvInit(C3D_GetTexEnv(2));
                if (textured==4) C3D_TexEnvInit(C3D_GetTexEnv(3));
            } else if (textured==2) C3D_TexEnvInit(C3D_GetTexEnv(1));
            textured=material;
            C3D_TexEnv *env=C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            if (textured) {
                C3D_TexEnvSrc(env,C3D_Both,GPU_TEXTURE0,GPU_PRIMARY_COLOR,0);
                C3D_TexEnvFunc(env,C3D_Both,GPU_MODULATE);
                if (b->normal) {
                    /* DOT3 works in signed, centred RGB. Only RGB changes:
                     * alpha still comes from the cutout and/or vertex.
                     * Multiply by two so a .5 response is neutral. */
                    C3D_TexEnvSrc(env,C3D_RGB,GPU_TEXTURE1,GPU_CONSTANT,0);
                    C3D_TexEnvFunc(env,C3D_RGB,GPU_DOT3_RGB);
                    key=0;
                    C3D_TexEnv *base=C3D_GetTexEnv(1);
                    C3D_TexEnvInit(base);
                    C3D_TexEnvSrc(base,C3D_RGB,GPU_PREVIOUS,GPU_TEXTURE0,0);
                    C3D_TexEnvFunc(base,C3D_RGB,GPU_MODULATE);
                    C3D_TexEnvScale(base,C3D_RGB,GPU_TEVSCALE_2);
                    C3D_TexEnv *color=C3D_GetTexEnv(2);
                    C3D_TexEnvInit(color);
                    C3D_TexEnvSrc(color,C3D_RGB,GPU_PREVIOUS,GPU_PRIMARY_COLOR,0);
                    C3D_TexEnvFunc(color,C3D_RGB,GPU_MODULATE);
                }
                if (b->cropped==CTR_HAZE_BATCH) {
                    /* Opaque world surfaces use primary alpha for transmission.
                     * Restore the exact cutout mask from the original texture.
                     * Blend the fog with the textured RGB in a single draw. */
                    C3D_TexEnvFunc(env,C3D_Alpha,GPU_REPLACE);
                    C3D_TexEnv *fog=C3D_GetTexEnv(b->normal ? 3 : 1);
                    C3D_TexEnvInit(fog);
                    C3D_TexEnvColor(fog,scene.haze);
                    C3D_TexEnvSrc(fog,C3D_RGB,GPU_PREVIOUS,GPU_CONSTANT,GPU_PRIMARY_COLOR);
                    C3D_TexEnvOpRgb(fog,GPU_TEVOP_RGB_SRC_COLOR,GPU_TEVOP_RGB_SRC_COLOR,
                                     GPU_TEVOP_RGB_SRC_ALPHA);
                    C3D_TexEnvFunc(fog,C3D_RGB,GPU_INTERPOLATE);
                }
            } else {
                C3D_TexEnvSrc(env,C3D_Both,GPU_PRIMARY_COLOR,0,0);
                C3D_TexEnvFunc(env,C3D_Both,GPU_REPLACE);
            }
        }
        if (b->normal) {
            if (key!=b->key) {
                key=b->key;
                C3D_TexEnvColor(C3D_GetTexEnv(0),key);
            }
            if (normal!=b->normal || normal_wrap!=b->wrap) {
                normal=b->normal;
                normal_wrap=b->wrap;
                C3D_TexSetWrap(normal,pica_wrap(b->wrap),pica_wrap(b->wrap>>1));
                C3D_TexBind(1,normal);
            }
        }
        int faces=plan ? plan->faces : (b->attr>>6)&3;
        if (old_faces!=faces) {
            old_faces=faces;
            C3D_CullFace(faces==3 ? GPU_CULL_NONE : faces==2 ? GPU_CULL_BACK_CCW : GPU_CULL_FRONT_CCW);
        }
        int mode=plan ? plan->depth :
            (b->attr&(1<<14)) | (((b->attr>>16)&31)==31 || (b->attr & (1<<11)));
        if (depth!=mode) {
            depth=mode;
            C3D_DepthTest(true,(mode&(1<<14)) ? GPU_GEQUAL : GPU_GREATER, (mode&1) ? GPU_WRITE_ALL : GPU_WRITE_COLOR);
        }
        if (crop!=(b->cropped==PICA_SCREEN)) {
            crop=b->cropped==PICA_SCREEN;
            unsigned edge = width/10;
            C3D_SetScissor(crop?GPU_SCISSOR_NORMAL:GPU_SCISSOR_DISABLE,edge,y,width-edge,y+height);
        }
bind_diffuse:
        if (plan ? (plan->changes&STEREO_TEX) :
            (b->tex && (b->tex!=last || old_wrap!=b->wrap))) {
            last=b->tex; old_wrap=b->wrap;
            C3D_TexSetWrap(last,pica_wrap(b->wrap),pica_wrap(b->wrap>>1));
            C3D_TexBind(0,last);
        }
        if (next_loose<loose.n && loose.batch[next_loose]==i) {
            C3D_DrawArrays(GPU_TRIANGLES,loose.slot[next_loose],loose.count[next_loose]);
            /* Separate the remaining ordered field draws as a precaution.
             * The two primitive writes alone did not prevent battle hangs. */
            GPUCMD_AddMaskedWrite(GPUREG_PRIMITIVE_CONFIG,8,0);
            GPUCMD_AddMaskedWrite(GPUREG_PRIMITIVE_CONFIG,8,0);
            GPUCMD_AddWrite(GPUREG_FRAMEBUFFER_FLUSH,1);
            i=loose.last[next_loose++];
        } else if (scene.indices)
            C3D_DrawElements(GPU_TRIANGLES,b->count,C3D_UNSIGNED_SHORT,indices+b->first);
        else
            C3D_DrawArrays(GPU_TRIANGLES,b->first,b->count);
    }
    /* The compositor quads use this same shader and the ordinary layout. */
    if (curved && !actor) C3D_BoolUnifSet(GPU_VERTEX_SHADER,perspective_depth,false);
    if (resident) C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.flag,false);
    if (wide_skin) C3D_BoolUnifSet(GPU_VERTEX_SHADER,skin.wide,false);
    if (offset!=&zero_offset)
        C3D_FVUnifSet(GPU_VERTEX_SHADER,rigid.uniform,0,0,0,0);
    if (scroll!=&zero_offset)
        C3D_FVUnifSet(GPU_VERTEX_SHADER,rigid.tex_offset,0,0,0,0);
    if (normal) C3D_TexBind(1,&neutral_map);
    if (textured>=3) {
        for (int i=0;i<textured;++i) C3D_TexEnvInit(C3D_GetTexEnv(i));
    } else if (textured==2) {
        C3D_TexEnvInit(C3D_GetTexEnv(1));
        C3D_TexEnvFunc(C3D_GetTexEnv(0),C3D_Alpha,GPU_MODULATE);
    }
    if (scene.packed && (right || scene.height==192)) {
        C3D_BindProgram(&shader);
        C3D_SetAttrInfo(&compact.regular);
        C3D_SetBufInfo(&compact.regular_buffers);
    }
#ifdef CTR_MONO_STREAM
    if (pica_mono_stream) mono_bind(0);
#endif
}

static void draw_eye(unsigned y, int right)
{
    if (!right) pica_prepare_textures();
    draw_view(y,right,scene.width,192);
}

const unsigned char *pica_draw(unsigned used)
{
    /* Byte-compare small scenes, including batch order, uniforms, textures
     * and both projections. The readback is immutable between transfers. */
    battle_prepare_draw();
    scene.used=used;
    const size_t n=offsetof(PicaFrame,batch)+scene.n*sizeof(PicaBatch);
    const size_t bytes=vertex_bytes(used);
    const size_t ib=scene.indices*sizeof(*indices);
    const u16 *staged=battle_elements.active ? battle_elements.cpu : indices;
    const int small=!skin.draws && !rigid.draws && !object.draws && bytes<=sizeof(saved) && ib<=sizeof(saved_indices);
    if (can_reuse && small && !memcmp(&previous,&scene,n)
        && (!ib || !memcmp(saved_indices,staged,ib))
        && !memcmp(saved,vertices,bytes)) return (const u8*)readback;
    can_reuse=small;
    if (can_reuse) {
        memcpy(&previous,&scene,n);
        memcpy(saved,vertices,bytes);
        if (ib) memcpy(saved_indices,staged,ib);
    }
    const unsigned w=scene.width,h=scene.height;
    C3D_RenderTarget *rt=target[h==384 ? 2 : w==320];
    C3D_FrameBegin(0);
    C3D_RenderTargetClear(rt,C3D_CLEAR_ALL,scene.clear,0);
    C3D_FrameDrawOn(rt);
    C3D_AlphaTest(true,GPU_GREATER,scene.alpha);
    flush_geometry(used);
    /* PICA viewport coordinates start at the bottom of the render target. */
    draw_eye(h-192,0);
    if (h==384) draw_eye(0,1);
    const unsigned flags=GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                         GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8);
    /* Software composition needs both eyes in linear memory. Keep the
     * transfer behind the draw, then wait once before touching its bytes. */
    int queued=CTR_TEMPO_ACTIVE && C3Di_RenderQueueWaitDone;
    if (queued) C3D_FrameSplit(GX_CMDLIST_FLUSH);
    else C3D_FrameEnd(GX_CMDLIST_FLUSH);
    C3D_SyncDisplayTransfer(rt->frameBuf.colorBuf,GX_BUFFER_DIM(w,h),
                            readback,GX_BUFFER_DIM(w,h),flags);
    if (queued) {
        C3D_FrameEnd(GX_CMDLIST_FLUSH);
        C3Di_RenderQueueWaitDone();
    }
    GSPGPU_InvalidateDataCache(readback,w*h*4);
    return (const u8*)readback;
}

#include "feedback.inc"
