/* Each live PICA texture has a single index entry until it is freed.
 * One-based links leave zero for the empty chain. All dimensions and
 * the variant still participate in equality, even on a hash hit. */
static u16 ctr_bind_head[512],ctr_bind_next[CACHE_SIZE];
static unsigned ctr_bind_free;

static inline unsigned ctr_bind_key(u64 hash,unsigned variant)
{
    return ((unsigned)(hash^(hash>>32))+173*variant)&511;
}

static inline void ctr_bind_discard(CachedTexture *c)
{
    if (CTR_SUMMIT_ACTIVE) {
        const unsigned id=c-cache;
        ctr_forget_raw(id);
        u16 *p=&ctr_bind_head[ctr_bind_key(c->hash,c->variant)];
        while (*p && *p!=id+1) p=&ctr_bind_next[*p-1];
        if (*p) *p=ctr_bind_next[id];
        if (id<ctr_bind_free) ctr_bind_free=id;
    }
    C3D_TexDelete(&c->tex);
    c->epoch=0;
}

static inline void ctr_bind_insert(CachedTexture *c,unsigned key)
{
    const unsigned id=c-cache;
    ctr_bind_next[id]=ctr_bind_head[key];
    ctr_bind_head[key]=id+1;
}

static inline CachedTexture *ctr_bind_find(unsigned key,u64 hash,unsigned variant,
                                          unsigned w,unsigned h)
{
    if (ctr_collect) ++ctr_bind_checks;
    for (unsigned k=ctr_bind_head[key];k;k=ctr_bind_next[k-1]) {
        CachedTexture *c=&cache[k-1];
        if (c->hash!=hash || c->variant!=variant ||
            c->tex.width!=w || c->tex.height!=h) continue;
        if (ctr_collect) ++ctr_bind_current;
        return c;
    }
    return NULL;
}

static inline CachedTexture *ctr_bind_victim(void)
{
    /* Holes always win the original oldest-first scan. Advance the
     * lower bound lazily so a failed allocation leaves the hole open. */
    while (ctr_bind_free<CACHE_SIZE && cache[ctr_bind_free].epoch)
        ++ctr_bind_free;
    if (ctr_bind_free<CACHE_SIZE) return cache+ctr_bind_free;
    CachedTexture *old=NULL;
    for (unsigned i=0;i<CACHE_SIZE;++i) {
        CachedTexture *c=cache+i;
        if (c->epoch!=epoch && (!old || c->epoch<old->epoch)) old=c;
    }
    return old;
}
