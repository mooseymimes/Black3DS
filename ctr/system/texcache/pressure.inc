/* Decoding when memory runs out. A picture that got no memory used to be
 * drawn as a white block, and the failure was stored like a result, so it
 * stayed white until its texture changed. Give up pictures that this swap
 * has not used, then the read-ahead caches, and decode again. */
extern void ctr_free_idle_caches(void) __attribute__((weak));

static uintptr_t ctr_tex_thread(void)
{
#ifdef __3DS__
    uintptr_t tls;
    __asm__("mrc p15, 0, %0, c13, c0, 3" : "=r"(tls));
    return tls;
#else
    return 1;
#endif
}
static uintptr_t ctr_tex_owner;

/* A few lines per session, so that a console log shows what ran short. */
static void ctr_tex_note(const char *what, u32 bytes)
{
#ifdef __3DS__
    static unsigned lines;
    if (lines >= 40) return;
    ++lines;
    const struct mallinfo m = mallinfo();
    fprintf(stderr, "Memory: %s %lu KiB at swap %lu, used %lu, free inside %lu of %lu KiB, pictures %u\n", what,
            (unsigned long)bytes / 1024, (unsigned long)ctr_tex_swap, (unsigned long)m.uordblks / 1024,
            (unsigned long)m.fordblks / 1024, (unsigned long)__ctru_heap_size / 1024, ctr_tex_bytes / 1024);
#else
    (void)what; (void)bytes;
#endif
}

static int ctr_tex_reclaim(void)
{
    static u32 idle_swap;
    /* A snapshot still borrows pictures from earlier swaps. */
    if (!g_snap_on) for (u32 age = 5; age; age = age == 5 ? 1 : 0) {
        unsigned freed = 0;
        for (u32 i = 0; i < g_n_store; ++i) {
            TexStore *s = &g_store[i];
            if (!s->tex.rgba || ctr_tex_swap - s->ctr_touched < age) continue;
            freed += ctr_tex_payload(s);
            ctr_tex_forget(s);
        }
        if (freed) {
            ctr_tex_note("freed old pictures", freed);
            return 1;
        }
    }
    if (ctr_free_idle_caches && idle_swap != ctr_tex_swap) {
        idle_swap = ctr_tex_swap;
        ctr_free_idle_caches();
        ctr_tex_note("freed read-ahead copies", 0);
        return 1;
    }
    if (ctr_tex_copy) {
        ctr_pool_lend();
        ctr_tex_note("gave the texture copy to pictures", CTR_POOL_PAGES * CTR_POOL_PAGE);
        return 1;
    }
    return 0;
}

/* For the game's own allocations. Pictures belong to the thread that draws. */
int ctr_make_room(void)
{
    if (ctr_tex_owner != ctr_tex_thread()) return 0;
    if (ctr_tex_reclaim()) return 1;
    /* The game cannot do without. */
    if (!ctr_pool) return 0;
    for (u32 i = 0; i < CTR_POOL_PAGES; ++i) if (ctr_pool_run[i]) return 0;
    free(ctr_pool);
    ctr_pool = NULL;
    ctr_tex_note("gave the texture copy to the game", CTR_POOL_PAGES * CTR_POOL_PAGE);
    return 1;
}

static u8 *ctr_tex_scratch(unsigned bank, u32 need)
{
    u8 *p;
    while (!(p = ctr_tex_workspace(bank, need)) && ctr_tex_reclaim());
    return p;
}

static void *ctr_tex_grow(void *old, size_t size)
{
    void *p;
    while (!(p = realloc(old, size)) && ctr_tex_reclaim());
    return p;
}

static int ctr_tex_decode(TexStore *s, u32 fmt, u32 w, u32 h, const u8 *texel, u32 bytes,
                          const u8 *pal, u32 pbytes, int keyed)
{
    int rc;
    ctr_tex_owner = ctr_tex_thread();
    do {
        errno = 0;
        ctr_pool_open = 1;
        rc = g3d_texture_decode(&s->tex, fmt, w, h, texel, bytes, pal, pbytes, keyed);
        ctr_pool_open = 0;
    } while (rc && errno == ENOMEM && ctr_tex_reclaim());
    if (rc && errno == ENOMEM) {
        /* Try again at the next swap. */
        ctr_tex_note("no room for a picture", 4u * w * h);
        s->ctr_revision = 0;
        s->hash = ~s->hash;
    }
    return rc;
}
