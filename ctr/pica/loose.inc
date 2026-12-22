/* See-through draws with their corners in order, without the index list.
 *
 * On a real New 3DS, a character shadow drawn from the shared index list
 * now and then came out as one large dark triangle. It used corners of the
 * furniture drawn next to it, in one eye, for one frame. The corners, the
 * indices and the commands in memory were right, and no emulator shows it.
 * In the bedroom, over 1,800 frames each, the shared list failed 8 times,
 * and 3 times with every draw's indices on cache lines of their own. Ordered
 * corners never failed, and neither did a pause around the draw. Clearing
 * the vertex cache first did not help.
 *
 * These draws are few and small, so copy their corners. The space behind
 * the index list is theirs alone: cells kept from an earlier frame may
 * still rely on any ordinary slot. */
enum { LOOSE_CORNERS=512, LOOSE_DRAWS=64, LOOSE_COUNT=96,
       LOOSE_START=PICA_CORNERS*sizeof(PicaVertex)+PICA_VERTICES*sizeof(u16) };
static struct {
    unsigned n;
    u16 batch[LOOSE_DRAWS],slot[LOOSE_DRAWS];
} loose;
static void flush_range(void *base, unsigned start, unsigned end);
_Static_assert(!(LOOSE_START%32), "loose corners start on a cache line");

/* Call with the final corners and indices, before either eye is drawn. */
static void loose_prepare(void)
{
    loose.n=0;
    if (!indices || !scene.indices || scene.packed) return;
    const unsigned size=pica_stride(),first=(LOOSE_START+size-1)/size;
    const unsigned end=(LOOSE_START+LOOSE_CORNERS*sizeof(PicaVertex))/size;
    u8 *const base=(u8 *)vertices;
    unsigned at=first,pose=0;
    for (unsigned i=0;i<scene.n && loose.n<LOOSE_DRAWS;++i) {
        const PicaBatch *b=scene.batch+i;
        /* A skinned corner also selects its bones. Leave those alone. */
        if (pose<skin.draws && skin.draw[pose].batch==i) { ++pose; continue; }
        if (((b->attr>>16)&31)==31 || !b->count || b->count>LOOSE_COUNT || b->count>end-at) continue;
        for (unsigned k=0;k<b->count;++k)
            memcpy(base+(at+k)*size,base+indices[b->first+k]*size,size);
        loose.batch[loose.n]=i;
        loose.slot[loose.n++]=at;
        at+=b->count;
    }
    flush_range(vertices,first*size,at*size);
}
