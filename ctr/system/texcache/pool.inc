/* A shortage of memory is mostly a shortage of large pieces. The copy of
 * texture memory is one, so then it holds decoded pictures instead, and
 * stays out of the general heap, where it would be cut up again. */
enum { CTR_POOL_PAGE = 4096, CTR_POOL_PAGES = (TEX_SPACE + PAL_SPACE) / CTR_POOL_PAGE };
static u8 *ctr_pool;
static u8 ctr_pool_run[CTR_POOL_PAGES]; /* length at the first page, 255 after it */
static int ctr_pool_open;               /* only while the store decodes */
/* The swap at which the copy was given up, or zero. */
static u32 ctr_tex_lent;

static int ctr_in_pool(const void *p)
{
    return ctr_pool && (const u8 *)p >= ctr_pool && (const u8 *)p < ctr_pool + CTR_POOL_PAGES * CTR_POOL_PAGE;
}

/* texture.c allocates and frees through these three. */
void *ctr_rgba_malloc(size_t size)
{
    if (ctr_pool && ctr_pool_open && size >= CTR_POOL_PAGE) {
        const size_t need = (size + CTR_POOL_PAGE - 1) / CTR_POOL_PAGE;
        size_t run = 0;
        for (size_t i = 0; i < CTR_POOL_PAGES; ++i) {
            run = ctr_pool_run[i] ? 0 : run + 1;
            if (run != need) continue;
            const size_t first = i + 1 - need;
            memset(ctr_pool_run + first, 255, need);
            ctr_pool_run[first] = (u8)need;
            return ctr_pool + first * CTR_POOL_PAGE;
        }
    }
    return malloc(size);
}

void *ctr_rgba_calloc(size_t count, size_t size)
{
    void *p = ctr_rgba_malloc(count * size);
    return p ? memset(p, 0, count * size) : NULL;
}

void ctr_rgba_free(void *p)
{
    if (!ctr_in_pool(p)) {
        free(p);
        return;
    }
    const size_t first = (size_t)((u8 *)p - ctr_pool) / CTR_POOL_PAGE;
    memset(ctr_pool_run + first, 0, ctr_pool_run[first]);
}

/* Entries keep their place: the caller and the hash chains refer to them. */
static void ctr_tex_forget(TexStore *s)
{
    ctr_tex_bytes -= ctr_tex_payload(s);
    g3d_texture_free(&s->tex);
    memset(&s->tex, 0, sizeof s->tex);
    s->ok = 0;
    s->ctr_revision = 0;
    s->hash = ~s->hash;
}

static void ctr_pool_lend(void)
{
    ctr_pool = ctr_tex_copy;
    ctr_tex_copy = NULL;
    ctr_tex_unavailable = 1;
    ctr_tex_lent = ctr_tex_swap;
    memset(ctr_pool_run, 0, sizeof ctr_pool_run);
    memset(ctr_tex_pages, 0, sizeof ctr_tex_pages);
    memset(ctr_tex_blocks, 0, sizeof ctr_tex_blocks);
    for (u32 i = 0; i < g_n_store; ++i) g_store[i].ctr_revision = 0;
}

/* Between swaps, once there is room. */
static void ctr_pool_return(void)
{
    if (g_hw.n_cache || g_snap_on) return;
    for (u32 i = 0; i < g_n_store; ++i)
        if (ctr_in_pool(g_store[i].tex.rgba)) ctr_tex_forget(&g_store[i]);
    ctr_tex_copy = ctr_pool;
    ctr_pool = NULL;
    ctr_tex_lent = ctr_tex_unavailable = 0;
}

