/* In the common narrow ADPCM lane the DS first truncates
 * (pcm * volume) / divider, then pans that integer level. A gain
 * divisible by the divider allows folding both gains into constants.
 * The coefficient is at most 128*128 and each product fits s32. Other
 * gains retain the first truncation, including for negative levels. */
static inline __attribute__((always_inline))
u32 ctr_sprint_render(const s32 *restrict samples, CtrStereo32 *restrict dst, u32 n,
                      u64 time, u64 inc, s32 left, s32 right, int gain, int center)
{
    #pragma GCC unroll 2
    for (; n; ++dst, time+=inc, --n) {
        const s32 pcm=samples[time>>32];
        const s32 level=center ? ctr_gain_level(gain,pcm) : pcm;
        CtrStereo32 q=*dst;
        q.l+=level*left;
        q.r+=level*right;
        *dst=q;
    }
    return (u32)time;
}

/* Keep this outside the decoder's stack frame. Use constant gain modes
 * so the compiler can specialize the loop before allocating ARM registers. */
static __attribute__((noinline))
void ctr_sprint_fold(Chan *c, CtrStereo32 *restrict dst, u32 n, int pan, const s32 *restrict samples, int scale)
{
    c->acc=ctr_sprint_render(samples,dst,n,c->acc,c->inc,(128-pan)*scale,pan*scale,0,0);
}

static __attribute__((noinline))
void ctr_sprint_mid(Chan *c, CtrStereo32 *restrict dst, u32 n, int gain, const s32 *restrict samples)
{
    c->acc=ctr_sprint_render(samples,dst,n,c->acc,c->inc,64,64,gain,1);
}

static inline __attribute__((always_inline))
void ctr_sprint_words(Chan *c, CtrStereo32 *restrict dst, u32 n, int pan, const s32 *restrict samples)
{
    const int div=ctr_div[c->shift];
    if (c->volume & ((1<<div)-1)) {
        if (pan!=64) {
            ctr_render_words(c,dst,n,pan,samples);
            return;
        }
        ctr_sprint_mid(c,dst,n,c->volume<<(16-div),samples);
    } else if (c->volume) {
        const int scale=c->volume>>div;
        ctr_sprint_fold(c,dst,n,pan,samples,scale);
    } else {
        /* A muted voice still advances the decoder and its fractional clock. */
        c->acc=(u32)c->acc+n*(u32)c->inc;
    }
}
