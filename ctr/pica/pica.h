#pragma once

/* The boundary between the game ABI and libctru. Each batch uses one
 * texture, one depth mode and one front/back culling setting. */
typedef struct {
    float x,y,z,w, u,v,right_x;
    unsigned char r,g,b,a;
} PicaVertex;
/* Only single-eye wide draws can omit right_x. A joint vertex uses its
 * constant W lane for the pose row and restores W=1 in the same shader.
 * Clip-space vertices keep all four coordinates, full UVs and RGBA. */
typedef struct {
    float x,y,z,w,u,v;
    unsigned char r,g,b,a;
} PicaMonoVertex;
_Static_assert(sizeof(PicaMonoVertex)==28 && sizeof(PicaVertex)==32,"PICA stream strides");
#if (defined(__3DS__) && !defined(BLACK3DS_EXPERIMENTAL_PACKED)) || defined(CTR_TEST_MONO)
#define CTR_MONO_STREAM
extern int pica_mono_stream;
void pica_mono_begin(void);
#else
#define pica_mono_stream 0
#endif
static inline unsigned pica_stride(void)
{
    return pica_mono_stream ? sizeof(PicaMonoVertex) : sizeof(PicaVertex);
}
static inline PicaVertex *pica_at(PicaVertex *base,unsigned i)
{
    return (PicaVertex *)((unsigned char *)base+i*pica_stride());
}
static inline void pica_store(PicaVertex *base,unsigned i,PicaVertex v)
{
    if (pica_mono_stream)
        ((PicaMonoVertex *)base)[i]=(PicaMonoVertex){v.x,v.y,v.z,v.w,v.u,v.v,v.r,v.g,v.b,v.a};
    else base[i]=v;
}
typedef struct {
    /* Four little-endian signed pairs. PICA restores the bias on the
     * lower halves. The sixth alpha bit gates parallax per vertex. */
    unsigned int clip[4];
    short s,t;
    unsigned char r,g,b,a;
} PicaPacked;
_Static_assert(sizeof(PicaPacked)==24,"PICA attribute stride");
PicaPacked *pica_packed_buffer(void);
/* Eidos expands strips into individual polygons. The title submits 2,992
 * polygons and the starter screen submits 2,093. A quad emits six vertices. */
enum { PICA_POLYS = 4096, PICA_VERTICES = PICA_POLYS * 6,
       PICA_CORNERS = PICA_POLYS * 4 };
enum { PICA_WORLD, PICA_SCREEN, PICA_BILLBOARD };
PicaVertex *pica_begin(unsigned w, unsigned clear, unsigned alpha, int stereo);
/* Use after pica_begin for indexed scenes. In this mode first and count
 * refer to indices, while used still counts actual vertex records. */
unsigned short *pica_begin_indices(void);
void pica_projection(float focus, float gain, float lo, float hi, float pivot);
int pica_surface_batch(const unsigned char *rgba, unsigned tw, unsigned th,
                       unsigned long long hash, unsigned wrap, unsigned attr,
                       unsigned first, unsigned count, int cropped, unsigned bump, unsigned style);
/* Object-space meshes use (xyz/4096,1) and right_x=3*matrix_slot.
 * A projected mesh also applies the current eye's perspective shift.
 * Attach a snapshot of the raw GX matrices to the last surface batch.
 * Mark the resident prefix after writing it, even for a skipped draw. */
int pica_skin_available(void);
int pica_skin_batch(const int *clips, unsigned count, int depth);
void pica_skin_prefix(unsigned nvertices, unsigned nindices, int changed);
/* For projected indexed scenes, attach a clip-space translation to the
 * last surface. Tail data is flushed at write time, even on skipped swaps. */
int pica_rigid_available(void);
int pica_rigid_batch(float x, float y, float z, float w, float du, float dv);
enum { PICA_CELL_DRAWS=16 };
unsigned short *pica_battle_indices(unsigned short *normal,unsigned polygons);
void pica_battle_end(unsigned translated,unsigned kept,unsigned deferred,unsigned prefix);
void pica_rigid_flush(unsigned first, unsigned count);
static inline int pica_batch(const unsigned char *rgba,unsigned tw,unsigned th,
                             unsigned long long hash,unsigned wrap,unsigned attr,
                             unsigned first,unsigned count,int cropped)
{
    return pica_surface_batch(rgba,tw,th,hash,wrap,attr,first,count,cropped,0,0);
}
const unsigned char *pica_draw(unsigned used);
/* A DS text map occupies 32x32 cells with a 16-colour palette per cell.
 * Character pages may be absent when a VRAM bank is not mapped. */
typedef struct {
    const unsigned char *map, *chars[2], *palette;
} PicaTileLayer;
/* One 1D OBJ atlas, borrowed only until pica_direct returns. */
typedef struct {
    unsigned short a,b,c;
    unsigned char w,h,tx,ty;
} PicaObj;
typedef struct {
    const unsigned char *pages[5];
    unsigned n;
    PicaObj item[128];
} PicaObjBatch;
/* Static scenery keeps its 16-bit object coordinates and raw texel UVs.
 * pica_object_mesh returns a slot, and storage to fill on its first use. */
typedef struct {
    short x,y,z,w,s,t;
    unsigned char r,g,b,a;
} PicaObjectVertex;
_Static_assert(sizeof(PicaObjectVertex)==16,"PICA object stride");
int pica_object_ready(void);
void pica_object_begin(void);
void pica_object_cancel(void);
int pica_object_mesh(const void *mesh,unsigned arena,unsigned colors,unsigned vertices,unsigned indices,
                     PicaObjectVertex **v,unsigned short **e,unsigned *base);
void pica_object_flush(int slot);
/* Four rows for X, Y, (Z-W)/2 and W, then the UV scale and offset. */
int pica_object_batch(int slot,const unsigned char *rgba,unsigned tw,unsigned th,unsigned long long hash,
                      unsigned wrap,unsigned attr,const float *row);
int pica_sprint_ready(void);
/* A 64x64-cell map behind the 3D view, scrolled in pixels. */
typedef struct {
    PicaTileLayer tiles;
    unsigned hofs, vofs;
} PicaBackdrop;
typedef struct {
    PicaTileLayer bg[3];
    unsigned enabled, alpha, priority;
    const unsigned char *obj, *palette;
    /* For mixed-priority battle sprites a set bit selects the back plane. */
    const unsigned char *behind;
    const PicaObjBatch *quads;
    const PicaBackdrop *art;
} PicaBattle;
int pica_feedback(unsigned used, const PicaTileLayer *overlay, unsigned backdrop,
                  unsigned weight, unsigned char *bank);
void pica_feedback_wait(void);
void pica_feedback_finish(int commit);
int pica_direct(unsigned used, unsigned views, unsigned backdrop,
                const PicaTileLayer *hud, const PicaTileLayer *rear, unsigned alpha, int shade,
                const PicaBattle *battle, unsigned master);
