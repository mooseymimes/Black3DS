/* The sequencer already splits at every control change. Without a capture
 * feeding memory or another voice, the channels are independent throughout
 * this call. Mix one voice at a time and route it once per block. */
#include <stdint.h>
#include "system/stride.h"
#include "system/sprint.h"
#include "system/tempo.h"

/* Only the driver lane writes these counters. The reporting hook runs on
 * the same thread after the audio pump returns. */
static unsigned ctr_paired_frames, ctr_eligible_frames;
static unsigned tempo_seeded, tempo_blocks;
void ctr_tempo_audio_stats(unsigned *seeded,unsigned *blocks)
{
    *seeded=tempo_seeded;
    *blocks=tempo_blocks;
    tempo_seeded=tempo_blocks=0;
}
void ctr_audio_pair_stats(unsigned *paired, unsigned *eligible)
{
    *paired = ctr_paired_frames;
    *eligible = ctr_eligible_frames;
    ctr_paired_frames = ctr_eligible_frames = 0;
}
enum { CTR_AUDIO_BLOCK = 192 };  /* one ordinary sequencer interval fits */
typedef struct { s64 l, r; } CtrStereo;

static int ctr_audio_overlap(const s16 *out, u32 frames)
{
    if (!out) return 0;
    for (int i = 0; i < BW_SNDHW_CHANNELS; ++i) {
        const Chan *c = &g_hw.ch[i];
        if (c->busy && c->src) {
            uintptr_t a = (uintptr_t)out, b = (uintptr_t)c->src;
            size_t bytes = (size_t)(c->pnt + c->len) * 4;
            if (a >= b ? a - b < bytes : (b - a) / 4 < frames)
                return 1;
        }
    }
    return 0;
}

static inline int ctr_route(int select, int i, int bypass)
{
    if (!select) return !bypass;
    return (i == 1 && (select & 1)) || (i == 3 && (select & 2));
}

static inline s16 ctr_pcm16(s64 sum, int master)
{
    /* Even 16 hard-panned voices peak below 2^19 after the final shift.
     * Never truncate the mixed signal before applying the master gain. */
    const s32 value = (s32)((sum * master) >> 21);
#if defined(__arm__) && defined(__ARM_FEATURE_SAT)
    return (s16)__builtin_arm_ssat(value, 16);
#else
    return (s16)clip16(value);
#endif
}

/* The narrow mixer proves the combined accumulator fits in s32. Shift
 * the 7-bit master once per block so ARM11 can use the signed high word
 * of the product directly. The wide mixer still needs its 64-bit path. */
static inline s16 ctr_narrow_pcm16(s32 sum, s32 master_shifted)
{
    const s32 value = (s32)(((s64)sum * master_shifted) >> 32);
#if defined(__arm__) && defined(__ARM_FEATURE_SAT)
    return (s16)__builtin_arm_ssat(value, 16);
#else
    return (s16)clip16(value);
#endif
}

/* The music banks use ADPCM voices. During a run with no loop points or
 * end events, each nibble needs just one lookup. Pack the signed delta
 * above the next row offset (89 rows of 16 possible nibbles). */
static u32 ctr_adpcm[89 * 16];
#if (defined(__arm__) || defined(CTR_AUDIO_STAGE)) && !defined(CTR_AUDIO_REFERENCE)
/* An ADPCM step's sign affects the PCM, never the next step size.
 * Index the second transition with the original row, first magnitude
 * and second nibble. Both lookups can issue without waiting for a load.
 * This table is independent of the sample bank and decoder reset. */
#define CTR_ADPCM_PAIRS 1
static u32 ctr_adpcm_second[89 * 8 * 16];
#endif
static int ctr_adpcm_ready;
static void ctr_adpcm_init(void)
{
    for (unsigned row = 0; row < 89; ++row) {
        for (unsigned nib = 0; nib < 16; ++nib) {
            s32 delta = g_adpcm_diff[row][nib & 7];
            if (nib & 8) delta = -delta;
            ctr_adpcm[row * 16 + nib] = ((u32)delta << 11) |
                                         (g_adpcm_next[row][nib & 7] << 4);
        }
    }
#ifdef CTR_ADPCM_PAIRS
    for (unsigned i=0;i<89*8;++i)
        memcpy(ctr_adpcm_second+i*16,ctr_adpcm+16*g_adpcm_next[i/8][i%8],16*sizeof(u32));
#endif
    ctr_adpcm_ready = 1;
}

typedef struct { s32 l, r; } CtrStereo32;

static inline int ctr_adpcm_run(const Chan *c, u32 n)
{
    if (c->format != BW_SNDHW_FMT_ADPCM || c->dec_pos != c->pos + 1 ||
        c->out != c->dec_pcm || c->dec_pcm < -32767) return 0;
    const u32 last = c->pos + (u32)((c->acc + n * c->inc) >> 32);
    return last < c->n_samples && (c->loop_saved || last < c->loop_start);
}

/* A nibble advances the decoder even if the current pan or gain is zero.
 * The fast path starts at or above -32767. The two-sided ADPCM limit is
 * symmetric, unlike the signed PCM output range. */
typedef struct {
    const u8 *data;
    u32 k, row;
    s32 pcm;
} CtrAdpcm;

static inline __attribute__((always_inline)) void ctr_adpcm_delta(CtrAdpcm *d, u32 code)
{
    d->row = code & 0x7f0;
    d->pcm += (s32)code >> 11;
#if defined(__arm__) && defined(__ARM_FEATURE_SAT)
    d->pcm = __builtin_arm_ssat(d->pcm, 16);
    if (d->pcm == -32768) ++d->pcm;
#else
    if (__builtin_expect((u32)(d->pcm + 32767) > 65534u, 0))
        d->pcm = d->pcm < 0 ? -32767 : 32767;
#endif
}

static inline __attribute__((always_inline)) void ctr_adpcm_nibble(CtrAdpcm *d, unsigned nib)
{
    ctr_adpcm_delta(d,ctr_adpcm[d->row | nib]);
}

static inline __attribute__((always_inline)) s32 ctr_adpcm_pair(CtrAdpcm *d,unsigned byte)
{
#ifdef CTR_ADPCM_PAIRS
    const u32 second=ctr_adpcm_second[(d->row<<3) | ((byte&7)<<4) | (byte>>4)];
#endif
    ctr_adpcm_nibble(d,byte&15);
    const s32 first=d->pcm;
#ifdef CTR_ADPCM_PAIRS
    ctr_adpcm_delta(d,second);
#else
    ctr_adpcm_nibble(d,byte>>4);
#endif
    return first;
}

static inline __attribute__((always_inline)) void ctr_adpcm_step(CtrAdpcm *d)
{
    const u32 k = d->k++;
    ctr_adpcm_nibble(d, (d->data[k >> 1] >> ((k & 1) * 4)) & 15);
}

/* The single-voice products fit in s32 even for wide accumulators. */
static inline __attribute__((always_inline))
void ctr_adpcm_add(CtrStereo32 *mix, CtrStereo *wide, u32 f, s32 level,
                   int left, int right)
{
    if (mix) {
        mix[f].l += level * left;
        mix[f].r += level * right;
    } else {
        wide[f].l += level * left;
        wide[f].r += level * right;
    }
}

/* The timer changes only between blocks. A 32.32 increment advances by
 * its integer part plus at most one carry. If a block has exactly n ticks,
 * each frame must tick once, even for a slightly detuned instrument. */
static inline __attribute__((always_inline))
void ctr_adpcm_voice(Chan *c, CtrStereo32 *mix, CtrStereo *wide, u32 n,
                     int left, int right, int shift)
{
    const u64 inc = c->inc;
    const u32 frac = (u32)inc;
    const int volume = c->volume;
    u32 phase = (u32)c->acc;
    CtrAdpcm d = {c->src + 4, c->dec_pos, c->dec_index << 4, c->dec_pcm};
    if ((u32)((phase + n * inc) >> 32) == n) {
        for (u32 f = 0; f < n; ++f) {
            ctr_adpcm_add(mix, wide, f, (d.pcm * volume) >> shift, left, right);
            ctr_adpcm_step(&d);
        }
        phase += n * frac;
    } else if (!(inc >> 32)) {
        for (u32 f = 0; f < n; ++f) {
            ctr_adpcm_add(mix, wide, f, (d.pcm * volume) >> shift, left, right);
            phase += frac;
            if (phase < frac) ctr_adpcm_step(&d);
        }
    } else if ((inc >> 32) == 1) {
        for (u32 f = 0; f < n; ++f) {
            ctr_adpcm_add(mix, wide, f, (d.pcm * volume) >> shift, left, right);
            ctr_adpcm_step(&d);
            phase += frac;
            if (phase < frac) ctr_adpcm_step(&d);
        }
    } else {
        for (u32 f = 0; f < n; ++f) {
            ctr_adpcm_add(mix, wide, f, (d.pcm * volume) >> shift, left, right);
            const u64 time = inc + phase;
            phase = (u32)time;
            for (u32 ticks = (u32)(time >> 32); ticks; --ticks)
                ctr_adpcm_step(&d);
        }
    }
    c->acc = phase;
    c->pos = d.k - 1;
    c->dec_pos = d.k;
    c->dec_index = d.row >> 4;
    c->out = c->dec_pcm = d.pcm;
}

static void ctr_mix_voice(Chan *, CtrStereo *, u32, int, int);
static const int ctr_div[4] = {0, 1, 2, 4};
typedef struct {
    u32 n, mask[2], native, paired, group;
    CtrStereo32 *narrow[2];
    CtrStereo *wide[2];
} CtrVoices;

/* Sample the comparison mode once on the driver thread. A shared worker
 * may finish after the display has switched benchmark modes. */
static inline unsigned ctr_audio_native(void)
{
#ifdef CTR_AUDIO_REFERENCE
    return 0;
#elif defined(CTR_BENCHMARK) && CTR_BENCHMARK && defined(CTR_RIDGE_COMPARE)
    extern int ctr_bench_reference;
    return !ctr_bench_reference;
#else
    return 1;
#endif
}

/* ARM11 has too few registers for the combined decoder, fractional timer,
 * two gains and stereo accumulator. Decode pairs from a single byte first.
 * The buffer belongs to this call, including when a delayed worker resumes
 * after a retry. Tick zero is the held sample before the first advance. */
#if defined(__arm__) || defined(CTR_AUDIO_STAGE)
enum { CTR_DECODE_LIMIT = 4 * CTR_AUDIO_BLOCK };
static int ctr_stage_enabled = 1;

/* Generate the old halfword decoder as well as the word-indexed version
 * for runtime comparison, without branching inside the nibble loop. */
#define CTR_SAMPLE s16
#define CTR_STAGE ctr_stage_adpcm
#include "stage.inc"
#undef CTR_STAGE
#undef CTR_SAMPLE
#ifndef CTR_AUDIO_REFERENCE
#define CTR_SAMPLE s32
#define CTR_STAGE ctr_stage_words
#include "stage.inc"
#undef CTR_STAGE
#undef CTR_SAMPLE

/* Bound the wider scratch buffer to the same stack budget as the
 * halfword kernel. Faster timers keep the original decoder. */
enum { CTR_WORD_LIMIT = CTR_DECODE_LIMIT / 2 };
/* SMULWB treats the low half as signed PCM and shifts the full product
 * by exactly 16. This folds the DS divider into the voice gain before the
 * inner loop, including the floor for negatives. Pan still follows rounding. */
static inline __attribute__((always_inline))
int ctr_gain_level(int gain, s32 pcm)
{
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    s32 level;
    __asm__("smulwb %0,%1,%2" : "=r"(level) : "r"(gain), "r"(pcm));
    return level;
#else
    return (s32)(((s64)gain * (s16)pcm) >> 16);
#endif
}

/* Keep the sample base in a register, separate from the decoder's stack
 * frame. On ARM11 this allows indexed word loads and pairs of stereo
 * loads/stores without spilling either clock between output samples. */
static __attribute__((noinline))
void ctr_render_words(Chan *c, CtrStereo32 *restrict mix, u32 n, int pan, const s32 *restrict samples)
{
    const u64 inc = c->inc;
    const int gain = c->volume << (16 - ctr_div[c->shift]), left = 128 - pan;
    u64 time = c->acc;
    #pragma GCC unroll 2
    for (; n; ++mix, time += inc, --n) {
        const s32 level = ctr_gain_level(gain, samples[(u32)(time >> 32)]);
        CtrStereo32 out = *mix;
        out.l += level * left;
        out.r += level * pan;
        *mix = out;
    }
    c->acc = (u32)time;
}

#include "system/soundfast/sprint.inc"

/* The 32.32 timer takes either floor(inc) or ceil(inc) ticks at
 * each step. If a run has n ticks over n frames, every step takes
 * exactly one tick. Mix straight from the decoder, including the held
 * sample at the front and one final tick for the next call. */
static inline __attribute__((always_inline))
void ctr_unit_add(CtrStereo32 *restrict dst, s32 pcm, int gain,
                    int left, int right, int seed)
{
    const int level=ctr_gain_level(gain,pcm);
    if (seed) *dst=(CtrStereo32){level*left,level*right};
    else {
        CtrStereo32 prev=*dst;
        prev.l+=level*left;
        prev.r+=level*right;
        *dst=prev;
    }
}

static inline __attribute__((always_inline))
void ctr_unit_run(Chan *c,CtrStereo32 *restrict dst,u32 n,int pan,int seed)
{
    const int gain=c->volume<<(16-ctr_div[c->shift]);
    const int left=128-pan;
    CtrAdpcm d={c->src + 4, c->dec_pos, c->dec_index << 4, c->dec_pcm};
    const u8 *src=d.data+(d.k>>1);
    u32 frames=n;
    if ((d.k&1) && frames) {
        ctr_unit_add(dst++,d.pcm,gain,left,pan,seed);
        ctr_adpcm_nibble(&d,*src++ >> 4);
        --frames;
    }
    for (; frames>=2; frames-=2,dst+=2) {
        const unsigned packed=*src++;
        const s32 a=d.pcm;
        const s32 b=ctr_adpcm_pair(&d,packed);
        ctr_unit_add(dst,a,gain,left,pan,seed);
        ctr_unit_add(dst+1,b,gain,left,pan,seed);
    }
    if (frames) {
        ctr_unit_add(dst,d.pcm,gain,left,pan,seed);
        ctr_adpcm_nibble(&d,*src & 15);
    }
    c->pos+=n;
    c->dec_pos+=n;
    c->dec_index=d.row>>4;
    c->out=c->dec_pcm=d.pcm;
    c->acc=(u32)c->acc+n*(u32)c->inc;
}

/* Group instruments with identical pan settings, even as their
 * independent timers and gains change. Apply each DS divider first.
 * The unpanned sum is bounded by 16 * 32768 * 127, and the block's
 * existing gain check bounds both panned results to s32. */
static inline __attribute__((always_inline))
s32 ctr_pan_level(int gain,s32 pcm,s32 acc)
{
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    s32 sum;
    __asm__("smlawb %0,%1,%2,%3" : "=r"(sum) : "r"(gain), "r"(pcm), "r"(acc));
    return sum;
#else
    return acc+ctr_gain_level(gain,pcm);
#endif
}

/* The first grouped voice initializes the left column as temporary
 * mono storage. The last expands it to stereo before any other voice,
 * worker reduction or output routing can see the accumulator. */
static __attribute__((noinline))
void ctr_pan_render(Chan *c,CtrStereo32 *restrict dst,u32 n,const s32 *restrict samples,
                       int first,int last)
{
    const int gain=c->volume<<(16-ctr_div[c->shift]);
    const u64 inc=c->inc;
    u64 time=c->acc;
    if (first) {
        #pragma GCC unroll 2
        for (u32 f=0;f<n;++f,time+=inc)
            dst[f].l=ctr_gain_level(gain,samples[time>>32]);
    } else if (last) {
        const int pan=g_hw.master_pan>=0 ? g_hw.master_pan : c->pan;
        const int left=128-pan;
        #pragma GCC unroll 2
        for (u32 f=0;f<n;++f,time+=inc) {
            const int v=ctr_pan_level(gain,samples[time>>32],dst[f].l);
            dst[f]=(CtrStereo32){v*left,v*pan};
        }
    } else {
        #pragma GCC unroll 2
        for (u32 f=0;f<n;++f,time+=inc)
            dst[f].l=ctr_pan_level(gain,samples[time>>32],dst[f].l);
    }
    c->acc=(u32)time;
}

static __attribute__((noinline))
void ctr_pan_group(CtrStereo32 *dst,u32 n,u32 group)
{
    s32 samples[CTR_WORD_LIMIT+1] __attribute__((uninitialized));
    for (u32 bits=group;bits;bits&=bits-1) {
        Chan *c=g_hw.ch+__builtin_ctz(bits);
        const u32 ticks=(u32)((c->acc+c->inc*n)>>32);
        ctr_stage_words(c,samples,ticks);
        ctr_pan_render(c,dst,n,samples,bits==group,!(bits & (bits-1)));
    }
}

/* The first ordinary voice can initialize every stereo pair directly.
 * Preserve the same fractional timer, signed truncation before pan and
 * final decoder sample, even with zero gain or a muted side. */
static __attribute__((noinline))
void ctr_tempo_seed(Chan *c,CtrStereo32 *restrict dst,u32 n,int pan,u32 ticks)
{
    if (ticks==n) {
        ctr_unit_run(c,dst,n,pan,1);
        return;
    }
    s32 samples[CTR_WORD_LIMIT+1] __attribute__((uninitialized));
    ctr_stage_words(c,samples,ticks);
    const int gain=c->volume<<(16-ctr_div[c->shift]);
    const int left=128-pan;
    const u64 inc=c->inc;
    u64 time=c->acc;
    #pragma GCC unroll 2
    for (u32 f=0; f<n; ++f,time+=inc) {
        const int level=ctr_gain_level(gain,samples[time>>32]);
        dst[f]=(CtrStereo32){level*left,level*pan};
    }
    c->acc=(u32)time;
}

static __attribute__((noinline))
void ctr_resample_words(Chan *c, CtrStereo32 *restrict mix, u32 n, int pan, u32 ticks, unsigned native)
{
    if ((native & 4u) && ticks==n && c->volume) {
        ctr_unit_run(c,mix,n,pan,0);
        return;
    }
    s32 samples[CTR_WORD_LIMIT + 1] __attribute__((uninitialized));
    ctr_stage_words(c, samples, ticks);
    if (native & 4u) {
        ctr_sprint_words(c, mix, n, pan, samples);
        return;
    }
    if (native & 2u) {
        ctr_render_words(c, mix, n, pan, samples);
        return;
    }
    const u64 inc = c->inc;
    const int gain = c->volume << (16 - ctr_div[c->shift]), left = 128 - pan;
    u64 time = c->acc;
    CtrStereo32 *end = mix + n;
    for (; mix != end; ++mix, time += inc) {
        const s32 level = ctr_gain_level(gain, samples[(u32)(time >> 32)]);
        CtrStereo32 out = *mix;
        out.l += level * left;
        out.r += level * pan;
        *mix = out;
    }
    c->acc = (u32)time;
}
#endif

static __attribute__((noinline))
void ctr_resample_voice(Chan *c, CtrStereo32 *mix, u32 n, int pan, u32 ticks)
{
    /* ctr_stage_adpcm initializes [0,ticks]. The 32.32 clock cannot
     * select a sample beyond that range, even on its final carry. */
    s16 samples[CTR_DECODE_LIMIT + 1] __attribute__((uninitialized));
    ctr_stage_adpcm(c, samples, ticks);
    const u64 inc = c->inc;
    const int shift = ctr_div[c->shift], volume = c->volume, left = 128 - pan;
    u64 time = c->acc;
    CtrStereo32 *end = mix + n;
    for (; mix != end; ++mix, time += inc) {
        const s32 level = (samples[(u32)(time >> 32)] * volume) >> shift;
        mix->l += level * left;
        mix->r += level * pan;
    }
    c->acc = (u32)time;
}
#endif

/* Share one copy of the specialized decoder between normal, snapshot and
 * retry calls. Even on a retry the real channel advances exactly once. */
static __attribute__((noinline,nonnull(1,2)))
void ctr_narrow_voice(Chan *c, CtrStereo32 *mix, u32 n, int pan, unsigned native)
{
    (void)native;
#if defined(__arm__) || defined(CTR_AUDIO_STAGE)
    const u32 ticks = (u32)((c->acc + c->inc * n) >> 32);
    if (ctr_stage_enabled && ticks <= CTR_DECODE_LIMIT) {
#ifndef CTR_AUDIO_REFERENCE
        if (native && ticks <= CTR_WORD_LIMIT) {
            ctr_resample_words(c, mix, n, pan, ticks, native);
            return;
        }
#endif
        ctr_resample_voice(c, mix, n, pan, ticks);
        return;
    }
#endif
    ctr_adpcm_voice(c,mix,NULL,n,128-pan,pan,ctr_div[c->shift]);
}

/* Called under the driver's lock. Each channel belongs to exactly one
 * lane. The helper writes only its channels and its own accumulator.
 * Source bytes and pan/routing registers cannot change until both lanes
 * return. Capture, surround and overlapping output take the reference
 * path before any job is created. */
static void ctr_voice_lane(void *ctx, unsigned lane)
{
    const CtrVoices *job=ctx;
    CtrStereo32 *narrow=job->narrow[lane];
    CtrStereo *wide=job->wide[lane];
    u32 mask=job->mask[lane];
    if (narrow) {
        int seeded=0;
#if (defined(__arm__) || defined(CTR_AUDIO_STAGE)) && !defined(CTR_AUDIO_REFERENCE)
        if ((job->native&8u) && mask && ctr_stage_enabled) {
            const u32 group=job->group & mask;
            if (group & (group-1)) {
                ctr_pan_group(narrow,job->n,group);
                mask&=~group;
                seeded=1;
            } else {
                Chan *c=g_hw.ch+__builtin_ctz(mask);
                const u32 ticks=(u32)((c->acc+c->inc*job->n)>>32);
                if (ticks<=CTR_WORD_LIMIT) {
                    int pan=g_hw.master_pan>=0 ? g_hw.master_pan : c->pan;
                    ctr_tempo_seed(c,narrow,job->n,pan,ticks);
                    mask&=mask-1;
                    seeded=1;
                }
            }
            /* The synchronous driver lane alone owns the counters. */
            if (!lane) {
                tempo_blocks+=job->n;
                if (seeded) tempo_seeded+=job->n;
            }
        }
#endif
        if (!seeded) memset(narrow,0,job->n*sizeof(*narrow));
    } else memset(wide,0,job->n*sizeof(*wide));
    for (; mask; mask &= mask-1) {
        int i=__builtin_ctz(mask);
        Chan *c=&g_hw.ch[i];
        int pan=g_hw.master_pan>=0 ? g_hw.master_pan : c->pan;
        if (narrow) {
            ctr_narrow_voice(c,narrow,job->n,pan,job->native);
        } else {
            int bypass=(i==1 && g_hw.bypass1) || (i==3 && g_hw.bypass3);
            int left=ctr_route(g_hw.out_left,i,bypass) ? 128-pan : 0;
            int right=ctr_route(g_hw.out_right,i,bypass) ? pan : 0;
            ctr_mix_voice(c,wide,job->n,left,right);
        }
    }
}

/* Calibrate once for each of the two block sizes. Alternate ABBA so a
 * periodic long/short sequencer cadence won't favour either schedule.
 * Discard the slowest sample on each side (e.g. a context switch) and
 * require enough headroom for the second accumulator's final reduction. */
enum { CTR_TRIALS=32 };
typedef struct {
    unsigned count, enabled;
    u64 total[2], worst[2];
} CtrAudioTrial;

static void ctr_audio_sample(CtrAudioTrial *t, unsigned pair, unsigned work, u64 ticks)
{
    u64 cost=(ticks<<8)/work;
    t->total[pair]+=cost;
    if (cost>t->worst[pair]) t->worst[pair]=cost;
    if (++t->count==CTR_TRIALS) {
        u64 serial=t->total[0]-t->worst[0], parallel=t->total[1]-t->worst[1];
        t->enabled=parallel && parallel*100 < serial*85;
    }
}

/* The optional pool lives in par.c. The desktop differential can omit
 * the timing hook to exercise every eligible pair regardless of host CPU. */
extern int ctr_audio_ready(void) __attribute__((weak));
extern int ctr_audio_parallel(void (*fn)(void *,unsigned),void *job) __attribute__((weak));
extern unsigned long long ctr_stamp(void) __attribute__((weak));
extern int ctr_audio_shared_ready(void) __attribute__((weak));
extern void ctr_audio_offer(void (*fn)(void)) __attribute__((weak));
extern int ctr_audio_collect(void) __attribute__((weak));

/* Old 3DS grants only a share of the system core. Offer about one third
 * of a busy ADPCM block. This slot owns its input even if the game changes
 * banks or resets the driver while the helper is suspended. Its output is
 * the existing static second accumulator, unused on the serial path. */
enum { CTR_SHARE_VOICES = BW_SNDHW_CHANNELS/3 };
static struct {
    Chan voice[CTR_SHARE_VOICES];
    u8 bytes[CTR_SHARE_VOICES][4 + CTR_AUDIO_BLOCK + 1];
    CtrStereo32 *mix;
    u32 n, count, native;
} ctr_snapshot;
static int ctr_share_disabled;

static void ctr_mix_snapshot(void)
{
    memset(ctr_snapshot.mix,0,ctr_snapshot.n*sizeof(CtrStereo32));
    for (unsigned j=0; j<ctr_snapshot.count; ++j) {
        Chan *c=ctr_snapshot.voice+j;
        ctr_narrow_voice(c,ctr_snapshot.mix,ctr_snapshot.n,c->pan,ctr_snapshot.native);
    }
}

static int ctr_mix_shared(CtrVoices *job,u32 mask,unsigned voices)
{
    static CtrAudioTrial trial;
    static unsigned misses;
    const int calibrate=trial.count<CTR_TRIALS;
    const int offer=calibrate ? ((trial.count+1)&2)!=0 : trial.enabled;
    const u32 n=job->n;
    const u64 begin=calibrate ? ctr_stamp() : 0;
    u32 chosen=0, count=0;
    if (offer) {
        for (u32 bits=mask; bits && count<voices/3; bits&=bits-1) {
            const unsigned i=__builtin_ctz(bits);
            const Chan *c=g_hw.ch+i;
            /* At most two nibbles per frame. Include an odd starting
             * nibble, and never copy past the validated final tick. */
            if (c->inc>>33) continue;
            const u32 ticks=(u32)((c->acc+n*c->inc)>>32);
            if (!ticks) continue;
            Chan *d=ctr_snapshot.voice+count;
            *d=*c;
            d->src=ctr_snapshot.bytes[count];
            d->pan=g_hw.master_pan>=0 ? g_hw.master_pan : c->pan;
            d->dec_pos=c->dec_pos&1;
            memcpy(ctr_snapshot.bytes[count]+4,c->src+4+(c->dec_pos>>1),
                   (ticks+d->dec_pos+1)>>1);
            chosen|=1u<<i;
            ++count;
        }
        if (chosen) {
            ctr_snapshot.n=n;
            ctr_snapshot.native=job->native;
            ctr_snapshot.count=count;
            ctr_snapshot.mix=job->narrow[1];
            ctr_audio_offer(ctr_mix_snapshot);
        }
    }
    job->mask[0]=mask^chosen;
    ctr_voice_lane(job,0);
    const int done=chosen && ctr_audio_collect();
    if (chosen) misses=done ? 0 : misses+1;
    for (unsigned j=0; chosen; ++j,chosen&=chosen-1) {
        Chan *c=g_hw.ch+__builtin_ctz(chosen);
        if (done) {
            const Chan *d=ctr_snapshot.voice+j;
            c->dec_pos=(c->dec_pos&~1u)+d->dec_pos;
            c->pos=c->dec_pos-1;
            c->out=c->dec_pcm=d->dec_pcm;
            c->dec_index=d->dec_index;
            c->acc=d->acc;
        } else {
            int pan=g_hw.master_pan>=0 ? g_hw.master_pan : c->pan;
            ctr_narrow_voice(c,job->narrow[0],n,pan,job->native);
        }
    }
    /* Charge copying and the entire retry to the attempted policy. */
    if (calibrate) ctr_audio_sample(&trial,offer,voices*n,ctr_stamp()-begin);
    if (misses>=4 || (trial.count==CTR_TRIALS && !trial.enabled))
        ctr_share_disabled=1;
    return done;
}

static int ctr_mix_lanes(CtrVoices *job,u32 mask)
{
    static CtrAudioTrial trials[2];
    CtrAudioTrial *trial=NULL;
    u64 begin=0;
    unsigned work=0;
    int pair=0;
#if defined(__arm__) || defined(CTR_TEST_STAGE_TRIAL)
    /* Time only the first busy blocks that the game already plays.
     * Pick the decoder before offering any snapshots to a system worker.
     * From then on ctr_stage_enabled is immutable for both lanes. */
    static CtrAudioTrial decode;
    if (job->narrow[0] && ctr_stamp && decode.count < CTR_TRIALS) {
        unsigned cost = __builtin_popcount(mask) * job->n;
        int measure = job->n >= 96 && cost >= 1152;
        unsigned staged = ((decode.count + 1) & 2) != 0;
        job->mask[0] = mask;
        ctr_stage_enabled = measure && staged;
        if (ctr_stage_enabled) ctr_paired_frames += job->paired;
        if (measure) begin = ctr_stamp();
        ctr_voice_lane(job, 0);
        if (measure) {
            ctr_audio_sample(&decode, staged, cost, ctr_stamp() - begin);
            if (decode.count == CTR_TRIALS) {
                /* No second accumulator to reduce in this trial. */
                u64 scalar = decode.total[0] - decode.worst[0];
                u64 split = decode.total[1] - decode.worst[1];
                ctr_stage_enabled = split && split * 100 < scalar * 95;
            }
        }
        return 0;
    }
#endif
#if (defined(__arm__) || defined(CTR_AUDIO_STAGE)) && !defined(CTR_AUDIO_REFERENCE)
    if (ctr_stage_enabled) ctr_paired_frames += job->paired;
#endif
    if (!ctr_share_disabled && job->narrow[0] && job->n>=128 && ctr_stamp && ctr_audio_shared_ready &&
        ctr_audio_shared_ready()) {
        unsigned voices=__builtin_popcount(mask);
        if (voices>=10) return ctr_mix_shared(job,mask,voices);
    }
    if (job->n>=96 && ctr_audio_ready && ctr_audio_ready() &&
        (work=__builtin_popcount(mask)*job->n)>=1152) {
        CtrAudioTrial *t=&trials[work>=1920];
        int use_pair=t->enabled;
        if (!ctr_stamp) use_pair=1;
        else if (t->count<CTR_TRIALS) {
            trial=t;
            begin=ctr_stamp();
            use_pair=((t->count+1)&2)!=0;
        }
        if (use_pair) {
            u32 cost[2]={0}, lanes[2]={0};
            for (u32 bits=mask; bits; bits &= bits-1) {
                unsigned i=__builtin_ctz(bits);
                unsigned lane=cost[0]>cost[1];
                lanes[lane]|=1u<<i;
                /* Timers faster than output decode several nibbles. */
                cost[lane]+=2+(g_hw.ch[i].inc>>31);
            }
            job->mask[0]=lanes[0];
            job->mask[1]=lanes[1];
            pair=ctr_audio_parallel(ctr_voice_lane,job);
        }
    }
    if (!pair) {
        job->mask[0]=mask;
        ctr_voice_lane(job,0);
    }
    if (trial) ctr_audio_sample(trial,pair,work,ctr_stamp()-begin);
    return pair;
}

static inline __attribute__((always_inline))
void ctr_mix_irregular(Chan *, CtrStereo32 *, CtrStereo *, u32, int, int);

/* chip: voices the 3DS sound chip plays, absent from this mix. */
static int ctr_adpcm_block(s16 *out, u32 n, u32 chip)
{
    static CtrStereo32 mix[CTR_AUDIO_BLOCK], helper[CTR_AUDIO_BLOCK];
    if (!out || !g_adpcm_ready || g_hw.out_left || g_hw.out_right ||
        g_hw.bypass1 || g_hw.bypass3) return 0;

    /* Check every voice before advancing any. An end, loop marker or
     * minimum ADPCM header needs the general decoder for that voice only.
     * Keep the remaining voices eligible for the narrow parallel lanes. */
    u32 left = 0, right = 0, mask = 0, edges = 0, eligible = 0, paired = 0, group = 0;
#if (defined(__arm__) || defined(CTR_AUDIO_STAGE)) && !defined(CTR_AUDIO_REFERENCE)
    /* One 16-channel mask per pan. The upper half counts its voices,
     * so one pass finds the largest group. Only one group per lane can
     * seed the accumulator without another buffer or mixing pass. */
    u32 pans[128]={0};
#endif
    for (int i = 0; i < BW_SNDHW_CHANNELS; ++i) {
        const Chan *c = &g_hw.ch[i];
        if (chip >> i & 1) continue;
        if (!c->busy) {
            if (c->ended && c->hold && c->out) return 0;
            continue;
        }
        const int pan = g_hw.master_pan >= 0 ? g_hw.master_pan : c->pan;
        if (ctr_adpcm_run(c,n)) {
            mask |= 1u << i;
#if (defined(__arm__) || defined(CTR_AUDIO_STAGE)) && !defined(CTR_AUDIO_REFERENCE)
            eligible += n;
            const u32 ticks=(u32)((c->acc+c->inc*n)>>32);
            if (ticks<=CTR_WORD_LIMIT) {
                paired+=n;
                /* Preserve the direct decoder for one-tick instruments. */
                if (ticks!=n && c->volume) {
                    const u32 candidate=(pans[pan]+=0x10000u+(1u<<i));
                    if (candidate>group) group=candidate;
                }
            }
#endif
        } else edges |= 1u << i;
        const u32 gain = (c->volume * 16) >> ctr_div[c->shift];
        left += gain * (128 - pan);
        right += gain * pan;
    }
    /* Each gain unit contributes at most 32768/16 per side. Use the
     * existing 64-bit path if even a single sample could overflow. */
    if (!mask || left >= (1u << 20) || right >= (1u << 20)) return 0;
    if (!ctr_adpcm_ready) ctr_adpcm_init();
    CtrVoices job={.n=n, .native=ctr_audio_native(), .narrow={mix,helper}, .group=group&0xffffu};
#if (defined(__arm__) || defined(CTR_AUDIO_STAGE)) && !defined(CTR_AUDIO_REFERENCE)
    ctr_eligible_frames += eligible;
    if (job.native && CTR_STRIDE_ACTIVE) {
        job.native |= 2u;
        if (CTR_SPRINT_ACTIVE) job.native |= 4u;
        if (CTR_TEMPO_ACTIVE) job.native |= 8u;
        job.paired = paired;
    }
#else
    (void)eligible;
    (void)paired;
#endif
    int pair=ctr_mix_lanes(&job,mask);
    for (; edges; edges &= edges - 1) {
        Chan *c = &g_hw.ch[__builtin_ctz(edges)];
        const int pan = g_hw.master_pan >= 0 ? g_hw.master_pan : c->pan;
        ctr_mix_irregular(c, mix, NULL, n, 128 - pan, pan);
    }
    const s32 master_shifted = g_hw.master << 11;
    for (u32 f = 0; f < n; ++f) {
        out[2*f] = ctr_narrow_pcm16(mix[f].l + (pair ? helper[f].l : 0), master_shifted);
        out[2*f+1] = ctr_narrow_pcm16(mix[f].r + (pair ? helper[f].r : 0), master_shifted);
    }
    return 1;
}

/* Compile one version per accumulator width. For a block with both
 * regular and irregular voices the gain bound covers both sets. */
static inline __attribute__((always_inline))
void ctr_mix_irregular(Chan *c, CtrStereo32 *mix, CtrStereo *wide, u32 n, int left, int right)
{
    const int shift = ctr_div[c->shift], volume = c->volume;
    const u64 inc = c->inc;
    u32 phase = (u32)c->acc;
    u32 f = 0;
    if (c->busy && inc) {
        while (f < n) {
            const s32 level = (c->out * volume) >> shift;
            ctr_adpcm_add(mix, wide, f, level, left, right);
            ++f;
            const u64 time = inc + phase;
            phase = (u32)time;
            const u32 ticks = (u32)(time >> 32);
            if (ticks) {
                /* PCM reads need only the final tick. adpcm_at decodes
                 * every nibble up to the requested position. Keep the
                 * original routine for wraps, one-shot ends and PSG. */
                u32 next = c->pos + ticks;
                if (next < c->n_samples) {
                    c->pos = next;
                    c->out = sample_at(c, next);
                } else {
                    chan_tick(c, ticks);
                    if (!c->busy) break;
                }
            }
        }
        c->acc = phase;
    }
    /* A stopped timer or a one-shot with the hold bit remains audible. */
    if (f < n && (c->busy || (c->ended && c->hold))) {
        const s32 level = (c->out * volume) >> shift;
        for (; f < n; ++f)
            ctr_adpcm_add(mix, wide, f, level, left, right);
    }
}

static void ctr_mix_voice(Chan *c, CtrStereo *mix, u32 n, int left, int right)
{
    if (c->busy && ctr_adpcm_ready && ctr_adpcm_run(c,n))
        ctr_adpcm_voice(c,NULL,mix,n,left,right,ctr_div[c->shift]);
    else
        ctr_mix_irregular(c,NULL,mix,n,left,right);
}

#include "system/soundfast/voices.inc"

static void ctr_mix_cpu(s16 *out, u32 frames, u32 chip)
{
    /* The same driver lock that protects g_hw protects the work buffer. */
    static CtrStereo mix[CTR_AUDIO_BLOCK], helper[CTR_AUDIO_BLOCK];
    while (frames) {
        const u32 n = frames < CTR_AUDIO_BLOCK ? frames : CTR_AUDIO_BLOCK;
        if (ctr_adpcm_block(out, n, chip)) {
            out += 2*n;
            frames -= n;
            continue;
        }
        if (!ctr_adpcm_ready && g_adpcm_ready) ctr_adpcm_init();
        u32 mask=0;
        for (int i = 0; i < BW_SNDHW_CHANNELS; ++i) {
            Chan *c = &g_hw.ch[i];
            if (!(chip >> i & 1) && (c->busy || (c->ended && c->hold && c->out))) mask|=1u<<i;
        }
        CtrVoices job={.n=n, .wide={mix,helper}};
        int pair=ctr_mix_lanes(&job,mask);
        if (out) {
            const int master = g_hw.master;
            for (u32 f = 0; f < n; ++f) {
                out[2*f] = ctr_pcm16(mix[f].l + (pair ? helper[f].l : 0), master);
                out[2*f+1] = ctr_pcm16(mix[f].r + (pair ? helper[f].r : 0), master);
            }
            out += 2*n;
        }
        frames -= n;
    }
}

void bw_sndhw_mix(s16 *out, u32 frames)
{
    const int plain = g_hw.cap[0].busy || g_hw.cap[1].busy || g_hw.surround ||
                      ctr_audio_overlap(out, frames);
    const u32 chip = ctr_voice_block(plain ? NULL : out);
    u32 cpu = 0;
    if (ctr_voice.ready) {
        for (int i = 0; i < BW_SNDHW_CHANNELS; ++i)
            cpu += g_hw.ch[i].busy && !(chip >> i & 1);
        ctr_voice_stats.cpu += cpu * frames;
        if (out) ctr_voice.time += frames;
    }
    if (plain) {
        ctr_mix_reference(out, frames);
        return;
    }
    if (!chip) {
        ctr_mix_cpu(out, frames, 0);
        return;
    }
    if (cpu) ctr_mix_cpu(out, frames, chip);
    else memset(out, 0, frames * 2 * sizeof(*out));
    ctr_voice_advance(chip, frames);
}
