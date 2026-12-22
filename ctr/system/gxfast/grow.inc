/* The lists of one swap: corners, faces and corner numbers.
 *
 * A town fills more than 8,192 corners. Doubling then asked for 640 KiB in
 * one piece while the old list was still held. After the introduction and
 * two battles the heap has no such gap. Take the usual size at start-up,
 * while the heap is empty, and grow in small steps from there. */
extern int ctr_make_room(void) __attribute__((weak));
enum { CTR_LIST_CORNERS = 12288, CTR_LIST_FACES = 6144, CTR_LIST_INDICES = 24576,
       CTR_LIST_DOUBLE = 8192, CTR_LIST_STEP = 2048, CTR_LIST_WAIT = 65536 };

static int grow(void **p, u32 *cap, u32 need, u32 elem)
{
    /* A scene that does not fit asks again for every corner. Freeing
     * pictures each time would stall the game, so pause in between. */
    static u32 wait;
    if (need <= *cap) return 0;
    if (wait) { --wait; return -1; }
    u32 c = *cap ? *cap : 256u;
    while (c < need) c += c < CTR_LIST_DOUBLE ? c : CTR_LIST_STEP;
    void *n;
    while (!(n = realloc(*p, (size_t)c * elem)) && ctr_make_room && ctr_make_room());
    if (!n) { wait = CTR_LIST_WAIT; return -1; }
    *p = n;
    *cap = c;
    return 0;
}

/* The hardware path keeps these lists for the whole session. A failure
 * here leaves the list empty, and it grows later as before. */
void ctr_geom_reserve(G3dGeom *g)
{
    void *p;
    if (!g->verts && (p = malloc(CTR_LIST_CORNERS * sizeof *g->verts))) {
        g->verts = p;
        g->cap_verts = CTR_LIST_CORNERS;
    }
    if (!g->polys && (p = malloc(CTR_LIST_FACES * sizeof *g->polys))) {
        g->polys = p;
        g->cap_polys = CTR_LIST_FACES;
    }
    if (!g->idx && (p = malloc(CTR_LIST_INDICES * sizeof *g->idx))) {
        g->idx = p;
        g->cap_idx = CTR_LIST_INDICES;
    }
}

