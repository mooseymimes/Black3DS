/* The DS texture banks are small, but a decoded 4bpp picture occupies
 * eight times the source bytes. Count only owned RGBA allocations. */
static inline unsigned ctr_tex_payload(const TexStore *s)
{
    return s->tex.rgba ? 4u * s->tex.width * s->tex.height : 0;
}

unsigned ctr_decoded_bytes(void)
{
    return ctr_tex_bytes;
}

/* Called on the game thread between frames, e.g. before retrying a failed
 * overlay allocation. Snapshots can retain borrowed pictures past a swap.
 * The VRAM validation copy contains no pointers into this store. */
unsigned ctr_release_decoded_textures(void)
{
    if (g_hw.n_cache || g_snap_on) return 0;
    unsigned released = ctr_tex_bytes;
    store_clear();
    return released;
}

static void ctr_tex_trim(void)
{
    enum { budget = 2u * 1024u * 1024u, grace = 4u };
    static u32 last_swap, last_bytes, last_count;
    if (ctr_tex_bytes <= budget && g_n_store <= TEX_STORE_MAX) return;
    if (g_hw.n_cache || g_snap_on) return;
    /* A large but active scene may legitimately exceed either soft cap.
     * Check again after eight swaps, sooner if the store grows quickly. */
    if (ctr_tex_swap - last_swap < 8u &&
        ctr_tex_bytes <= last_bytes + 256u * 1024u &&
        g_n_store <= last_count + 128u) return;

    u32 kept = 0;
    for (u32 i = 0; i < g_n_store; ++i) {
        TexStore *s = &g_store[i];
        /* ctr_tex_advance already ran. Age 1 is the just-finished swap. */
        if (ctr_tex_swap - s->ctr_touched > grace) {
            ctr_tex_bytes -= ctr_tex_payload(s);
            g3d_texture_free(&s->tex);
            continue;
        }
        if (kept != i) g_store[kept] = *s;
        ++kept;
    }
    if (kept != g_n_store) {
        g_n_store = kept;
        memset(ctr_store_head, 0, sizeof ctr_store_head);
        for (u32 i = 0; i < kept; ++i) {
            TexStore *s = &g_store[i];
            unsigned bucket = ctr_bucket(s->key_tex, s->key_pal);
            s->ctr_next = ctr_store_head[bucket];
            ctr_store_head[bucket] = i + 1;
        }
    }
    last_swap = ctr_tex_swap;
    last_bytes = ctr_tex_bytes;
    last_count = g_n_store;
}
