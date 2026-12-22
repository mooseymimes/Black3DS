/* Resident object-space scenery. Included in render.inc.
 *
 * One fixed linear block holds the vertices, growing up, and the 16-bit
 * indices, growing down. Nothing in it is rewritten while a queued frame
 * could read it: new colours append another copy, and a full block is
 * emptied only behind the render queue. */
#ifndef CTR_OBJECT_BYTES
#define CTR_OBJECT_BYTES (384*1024)
#endif
enum { OBJECT_BYTES=CTR_OBJECT_BYTES, OBJECT_KEYS=256, OBJECT_DRAWS=96, OBJECT_ROWS=5 };
typedef struct {
    const void *mesh;
    unsigned arena,colors,vertices,count,first,indices;
} ObjectMesh;
typedef struct {
    C3D_Tex *tex;
    u32 attr;
    u16 wrap;
    u32 first,count;
    C3D_FVec row[OBJECT_ROWS];
} ObjectDraw;
/* Settings and counters are shared with the game side. */
#ifndef CTR_OBJECT_DEFAULT
#define CTR_OBJECT_DEFAULT 1
#endif
int pica_object_mode=CTR_OBJECT_DEFAULT;
CtrObjectStats ctr_object_stats;
static struct ObjectState {
    int flag,ready,full;
    unsigned draws,top,bottom,keys,wipes,pause;
    u8 *data;
    C3D_AttrInfo attributes,regular;
    C3D_BufInfo buffers,regular_buffers;
    ObjectMesh mesh[OBJECT_KEYS];
    ObjectDraw draw[OBJECT_DRAWS];
} object;
