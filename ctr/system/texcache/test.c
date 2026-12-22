/* Feed the real Eidos lookup and decoder with mutable 8 KiB mappings.
 * The Python runner compares PICA's 64-bit keys and every decoded pixel. */
#include "hw3d.c"
#include <assert.h>
#include <time.h>

enum { BLOCK = 8192, BLOCKS = (TEX_SPACE + PAL_SPACE)/BLOCK };
static u8 storage[BLOCKS][BLOCK], *mapping[BLOCKS];
static u32 version, random_state = 417;
static volatile u64 consumed;

u32 avatar_version(void) { return version; }

u8 *bw_vram_slot(int kind, u32 off, u32 *length)
{
    const int pal = kind == BW_VSLOT_TEXPAL;
    assert(pal || kind == BW_VSLOT_TEX);
    assert(off < (pal ? PAL_SPACE : TEX_SPACE));
    u32 page = (pal ? TEX_SPACE : 0) / BLOCK + off / BLOCK;
    if (length) {
        *length = 0;
        if (mapping[page]) {
            *length = BLOCK - off % BLOCK;
            for (u32 i=page+1; i<(pal ? BLOCKS : TEX_SPACE/BLOCK); ++i) {
                if ((uintptr_t)mapping[i] != (uintptr_t)mapping[page] + (i-page)*BLOCK)
                    break;
                *length += BLOCK;
            }
        }
    }
    return mapping[page] ? mapping[page] + off % BLOCK : NULL;
}

static u32 random_word(void)
{
    random_state = 1664525u * random_state + 1013904223u;
    return random_state;
}

static void sample(u32 fmt, u32 shift, u32 addr, u32 palette, int output)
{
    static G3dPoly p;
    g_hw.disp3dcnt = 1;
    g_hw.geom.polys = &p;
    p.teximage = (fmt<<26) | (shift<<23) | (shift<<20) | (addr>>3);
    p.pltt_base = palette;
    const G3dTexture *t = lookup(NULL, 0);
    assert(t && t->width == (8u<<shift) && t->height == (8u<<shift));
    consumed ^= g_lookup_hash;
    if (output) {
        fwrite(&g_lookup_hash, sizeof(g_lookup_hash), 1, stdout);
        fwrite(t->rgba, 4, t->width * t->height, stdout);
    }
}

static void check(void)
{
    for (u32 f=0; f<96; ++f) {
        /* Include unchanged swaps, raw pointer writes, remapping, holes,
         * and entries that are absent while an overlapping range changes. */
        if (f == 7) mapping[0] = NULL;
        if (f == 10) mapping[0] = storage[2];
        if (f == 12) mapping[TEX_SPACE/BLOCK] = NULL;
        if (f == 16) mapping[TEX_SPACE/BLOCK] = storage[BLOCKS-1];
        if (f == 31 || f == 42) ++version;
        if (f == 52) store_clear();
        if (f % 3 == 2) {
            storage[2][f] ^= 55;
            storage[0x20000/BLOCK][f] ^= 13;
            storage[0x30000/BLOCK][f] ^= 47;
            storage[BLOCKS-1][f % 16] ^= 19;
            storage[BLOCKS-1][BLOCK-1] ^= 3;
            storage[63][BLOCK-f] ^= 97;
        }
#ifdef CTR_TEST_CACHE
        if (f == 32) ctr_tex_swap = ~0u; /* exercise epoch rollover */
        if (f == 63) ctr_tex_unavailable = 1;
#endif
        for (u32 fmt=1; fmt<=7; ++fmt) {
            sample(fmt, 0, 0, 0, 1);
            sample(fmt, 2, 0x4000, 0x1fff, 1);
            if (f % 7 < 3) sample(fmt, 3, 0x7ff80, 0, 1);
            sample(fmt, 2, 0x1f80, 0x17ff, 1);
            sample(fmt, 3, 0x40000, 0, 1);
        }
        cache_clear();
    }
}

static void pressure(void)
{
    /* Twelve 256x256 PAL16 pictures expand to 3 MiB. The active set must
     * stay resident even while over budget, including alternating swaps. */
    enum { count = 12, image = 4 * 256 * 256, step = 256 * 256 / 2 };
    store_clear();
#ifdef CTR_TEST_CACHE
    ctr_tex_unavailable = 0;
    const u8 *pixels[count];
    assert(!ctr_decoded_bytes());
#endif
    for (u32 f = 0; f < 14; ++f) {
        for (u32 k = 0; k < count; ++k) {
            sample(G3D_TEXFMT_PAL16, 5, step * k, k, f == 0);
#ifdef CTR_TEST_CACHE
            if (!f) pixels[k] = g_hw.cache[k].tex.rgba;
            assert(pixels[k] == g_hw.cache[k].tex.rgba);
#endif
        }
#ifdef CTR_TEST_CACHE
        assert(ctr_release_decoded_textures() == 0);
#endif
        cache_clear();
#ifdef CTR_TEST_CACHE
        assert(g_n_store == count && ctr_decoded_bytes() == count * image);
#endif
    }
    g_snap_on = 1;
    for (u32 f = 0; f < 28; ++f) {
        u32 k = (f & 1) ? 7 : 11;
        sample(G3D_TEXFMT_PAL16, 5, step * k, k, f >= 26);
#ifdef CTR_TEST_CACHE
        assert(g_hw.cache[0].tex.rgba == pixels[k]);
#endif
        cache_clear();
        if (f == 11) {
#ifdef CTR_TEST_CACHE
            assert(ctr_release_decoded_textures() == 0);
            assert(g_n_store == count && ctr_decoded_bytes() == count * image);
#endif
            g_snap_on = 0;
        }
    }
#ifdef CTR_TEST_CACHE
    assert(g_n_store == 2 && ctr_decoded_bytes() == 2 * image);
#endif
    /* Replacing the pixels behind an existing key should not double count. */
    for (u32 f = 0; f < 3; ++f) {
        storage[11 * step / BLOCK][f] ^= 77;
        sample(G3D_TEXFMT_PAL16, 5, step * 11, 11, 1);
        cache_clear();
    }
#ifdef CTR_TEST_CACHE
    assert(ctr_release_decoded_textures() == 2 * image);
    assert(!ctr_decoded_bytes() && !g_n_store);
    assert(!ctr_release_decoded_textures());
#endif
    for (u32 k = 0; k < count; ++k)
        sample(G3D_TEXFMT_PAL16, 5, step * k, k, 1);
    cache_clear();
    store_clear();

    /* Trigger the entry-count limit below the byte budget. Hot survivors
     * include hash collisions, testing one-based chains after compaction. */
    for (u32 f = 0; f < 26; ++f) {
        for (u32 k = f < 10 ? 0 : 280; k < 550; ++k)
            sample(G3D_TEXFMT_PAL16, 0, k * 32u, k & 7u, f == 25);
        cache_clear();
#ifdef CTR_TEST_CACHE
        if (f < 10) assert(g_n_store == 550);
#endif
    }
#ifdef CTR_TEST_CACHE
    assert(g_n_store == 270 && ctr_decoded_bytes() == 270 * 8 * 8 * 4);
#endif
}

#ifdef CTR_TEST_CACHE
/* Refuse pictures once this many bytes of them are alive. */
static u32 picture_limit;
static unsigned refused, idle_calls;
void *__real_malloc(size_t);
void *__wrap_malloc(size_t n)
{
    if (picture_limit && n == 4 * 256 * 256 && ctr_tex_bytes + n > picture_limit) {
        ++refused;
        errno = ENOMEM;
        return NULL;
    }
    return __real_malloc(n);
}
/* The original decoder clears its picture. The faster one does not. */
void *__real_calloc(size_t, size_t);
void *__wrap_calloc(size_t n, size_t size)
{
    void *p = n * size == 4 * 256 * 256 ? __wrap_malloc(n * size) : __real_calloc(n, size);
    return p && n * size == 4 * 256 * 256 ? memset(p, 0, n * size) : p;
}
void ctr_free_idle_caches(void) { ++idle_calls; picture_limit += picture_limit & 1 ? 4 * 256 * 256 : 0; }

static unsigned shown(u32 first, u32 count, const u64 *hashes)
{
    enum { step = 256 * 256 / 2 };
    static G3dPoly p;
    unsigned good = 0;
    g_hw.disp3dcnt = 1;
    g_hw.geom.polys = &p;
    const G3dTexture *seen[12];
    for (u32 k = first; k < first + count; ++k) {
        p.teximage = (G3D_TEXFMT_PAL16<<26) | (5<<23) | (5<<20) | ((step*k)>>3);
        p.pltt_base = k;
        seen[k] = lookup(NULL, 0);
        if (!seen[k]) continue;
        ++good;
        assert(g_lookup_hash == hashes[k]);
        /* Making room must not take a picture this swap already draws. */
        for (u32 j = first; j < k; ++j) if (seen[j]) assert(g_hw.cache[j-first].tex.rgba);
    }
    unsigned live = 0;
    for (u32 i = 0; i < g_n_store; ++i) live += ctr_tex_payload(&g_store[i]);
    assert(live == ctr_tex_bytes);
    cache_clear();
    return good;
}

static void starve(void)
{
    enum { image = 4 * 256 * 256 };
    u64 hashes[12];
    store_clear();
    for (u32 k = 0; k < 12; ++k) {
        sample(G3D_TEXFMT_PAL16, 5, 256*256/2 * k, k, 0);
        hashes[k] = g_lookup_hash;
    }
    cache_clear();
    store_clear();
    picture_limit = 4 * image;
    /* A battle replaces the field: unused pictures make room at once. */
    assert(shown(0, 4, hashes) == 4 && !refused);
    assert(shown(4, 4, hashes) == 4 && refused);
    assert(shown(0, 4, hashes) == 4 && !idle_calls);
    /* Then the texture copy holds two of them, and stays theirs. */
    assert(shown(0, 6, hashes) == 6 && idle_calls == 1 && ctr_pool && !ctr_tex_copy);
    picture_limit = 3 * image;
    for (u32 f = 0; f < 5; ++f) assert(shown(f, 3, hashes) == 3);
    /* More than fits. What fits is drawn, the rest is tried every swap. */
    assert(shown(0, 6, hashes) >= 2 && shown(0, 6, hashes) < 6);
    picture_limit = 0;
    assert(shown(0, 6, hashes) == 6);
    ctr_pool_return();
    assert(!ctr_pool && ctr_tex_copy && shown(0, 6, hashes) == 6);
    /* The read-ahead caches go last, and that room is used. */
    store_clear();
    picture_limit = 4 * image + 1;
    idle_calls = 0;
    assert(shown(0, 5, hashes) == 5 && idle_calls == 1);
    /* Borrowed pictures of a snapshot stay. */
    picture_limit = 5 * image;
    g_snap_on = 1;
    assert(shown(5, 5, hashes) == 2 && ctr_tex_bytes == 7 * image);
    g_snap_on = 0;
    assert(shown(5, 5, hashes) == 5);
    /* The game asks between swaps, when only the last pictures are left. */
    picture_limit = 0;
    ctr_pool_return();
    assert(shown(5, 5, hashes) == 5 && ctr_tex_copy);
    assert(ctr_make_room() && !ctr_tex_bytes);
    assert(ctr_make_room() && ctr_make_room() && ctr_pool);
    assert(ctr_make_room() && !ctr_pool && !ctr_make_room());
    assert(!ctr_tex_copy && ctr_tex_unavailable && ctr_tex_lent);
    /* Without the copy, and after it is back, changes still show. */
    for (u32 k = 0; k < 3; ++k) {
        shown(0, 4, hashes);
        mapping[0][k] ^= 85; /* not storage[0] since check() */
        sample(G3D_TEXFMT_PAL16, 5, 0, 0, 0);
        assert(g_lookup_hash != hashes[0]);
        cache_clear();
        mapping[0][k] ^= 85; /* not storage[0] since check() */
        assert(shown(0, 4, hashes) == 4 && !ctr_tex_copy == !k);
        ctr_tex_lent = ctr_tex_unavailable = 0;
    }
    assert(ctr_tex_copy);
    store_clear();
    ctr_tex_owner = 2;
    assert(shown(0, 2, hashes) == 2 && ctr_tex_owner == 1);
    ctr_tex_owner = 2;
    assert(!ctr_make_room() && ctr_tex_bytes == 2 * image);
    store_clear();
}
#endif

static void bench(u32 fmt, u32 shift, u32 count, int animate)
{
    const u32 step = g3d_texture_byte_size(fmt, 8u<<shift, 8u<<shift);
    store_clear();
    clock_t start = 0;
    for (u32 f=0; f<=600; ++f) {
        if (f == 1) start = clock();
        if (animate) storage[f%16][f] ^= 23;
        for (u32 k=0; k<count; ++k)
            sample(fmt, shift, step*k, k%4, 0);
        cache_clear();
    }
    printf("%.2f\n", 1e6 * (clock()-start) / (600.0 * CLOCKS_PER_SEC));
}

int main(int argc, char **argv)
{
    (void)argv;
    for (u32 i=0; i<BLOCKS; ++i) {
        mapping[i] = storage[i];
        for (u32 j=0; j<BLOCK; ++j) storage[i][j] = random_word()>>24;
    }
    if (argc == 1) {
        check();
        pressure();
#ifdef CTR_TEST_CACHE
        starve();
#endif
    }
    else {
        bench(G3D_TEXFMT_PAL16, 3, 64, 0);
        bench(G3D_TEXFMT_DIRECT, 4, 8, 0);
        bench(G3D_TEXFMT_PAL256, 3, 32, 1);
        bench(G3D_TEXFMT_COMP, 3, 16, 0);
    }
    store_clear();
    return 0;
}
