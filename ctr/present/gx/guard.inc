/* Test builds only (CTR_GUARD). Emulated queues finish at once, so a write
 * to memory the GPU still reads would go unseen. Sum every page of linear
 * memory when a pair is handed over and compare before the next access. */
extern u32 __ctru_linear_heap, __ctru_linear_heap_size;
static u32 guard_sum[4096];
static unsigned guard_checks, guard_lines;
static struct { u32 page; unsigned hits; } guard_seen[64];

static u32 guard_page(const u32 *p)
{
    u32 a=1,b=0;
    for (unsigned i=0;i<1024;i+=4) {
        a+=p[i]^(p[i+1]<<1|p[i+1]>>31); b+=a;
        a+=p[i+2]^(p[i+3]<<3|p[i+3]>>29); b+=a;
    }
    return a^(b<<7|b>>25);
}

static void guard_begin(void)
{
    const unsigned n=__ctru_linear_heap_size/4096;
    for (unsigned i=0;i<n && i<4096;++i) guard_sum[i]=guard_page((const u32 *)(__ctru_linear_heap+4096*i));
    /* One deliberate stray write proves that the check can see one. */
    if (guard_checks==99) *(volatile u32 *)((u8 *)readback+320*384*4-4)^=1;
}

static const char *guard_owner(u32 at)
{
#define GUARD_IN(p,n) ((p) && at+4096>(u32)(p) && at<(u32)(p)+(n))
    if (GUARD_IN(ctr_voice.arena,ctr_voice.bytes)) return NULL;   /* the DSP's */
    if (GUARD_IN(vertices,PICA_CORNERS*sizeof(*vertices)+PICA_VERTICES*sizeof(u16))) return "vertices";
    if (GUARD_IN(object.data,OBJECT_BYTES)) return "scenery";
    if (GUARD_IN(readback,320*384*4)) return "readback";
    if (GUARD_IN(lcd.quads,30*sizeof(PicaVertex))) return "lcd quads";
    if (GUARD_IN(lcd.upload,256*384*4)) return "lcd upload";
    for (unsigned i=0;i<CACHE_SIZE;++i)
        if (cache[i].epoch && GUARD_IN(cache[i].tex.data,cache[i].tex.size))
            return cache[i].epoch+1>=epoch ? "texture in use" : "old texture";
    return "other";
#undef GUARD_IN
}

static void guard_end(void)
{
    const unsigned n=__ctru_linear_heap_size/4096;
    ++guard_checks;
    for (unsigned i=0;i<n && i<4096;++i) {
        const u32 at=__ctru_linear_heap+4096*i;
        const char *owner;
        if (guard_page((const u32 *)at)==guard_sum[i] || !(owner=guard_owner(at))) continue;
        unsigned k=0;
        while (k<64 && guard_seen[k].hits && guard_seen[k].page!=i) ++k;
        if (k==64 || guard_seen[k].hits++) continue;
        guard_seen[k].page=i;
        if (guard_lines++<64) fprintf(stderr,"GUARD page %u at %08lx changed: %s, check %u\n",i,(unsigned long)at,owner,guard_checks);
    }
    if (!(guard_checks%500)) {
        fprintf(stderr,"GUARD checks %u:",guard_checks);
        for (unsigned k=0;k<64 && guard_seen[k].hits;++k) fprintf(stderr," %lu=%u",(unsigned long)guard_seen[k].page,guard_seen[k].hits);
        fputc('\n',stderr);
    }
}
