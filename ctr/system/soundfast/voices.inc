/* The producer side of voices.h, part of snd_hw.c. A voice goes to the chip
 * at its first block only, with its whole wave decoded once and kept. It can
 * come back to the CPU at any time: the exact decoder state is rebuilt from
 * its position. Streams (channels the ARM9 set up directly) may be refilled
 * while they play, so those always stay on the CPU. */
#include "system/soundfast/voices.h"
extern void ctr_voice_flush(const void *, u32) __attribute__((weak));

CtrVoiceLink ctr_voice;
CtrVoiceStats ctr_voice_stats;
int ctr_voice_mode = 1;

enum { CTR_WAVES = 128, CTR_WAVE_LOOP = 1024, CTR_WAVE_ALIGN = 32 };
typedef struct {
    CtrVoiceWave w;             /* first: events point at it               */
    const u8 *src;
    size_t bytes;               /* source bytes covered                    */
    u32 format, samples, start; /* start: loop start, or ~0                */
    u32 mark, at, size, used;
} CtrWave;
static CtrWave ctr_wave[CTR_WAVES];
static u32 ctr_wave_clock;

/* bits, one per channel */
static u32 ctr_voice_fresh, ctr_voice_chip, ctr_voice_stable, ctr_voice_sent;
static struct { CtrWave *wave; u32 timer; int gain, pan; } ctr_sent[BW_SNDHW_CHANNELS];

static void ctr_voice_setup(int ch)
{
    const u32 bit = 1u << ch;
    ctr_voice_stable &= ~bit;
    ctr_voice_fresh &= ~bit;
    ctr_voice_chip &= ~bit;
}

static void ctr_voice_started(int ch)
{
    const u32 bit = 1u << ch;
    ctr_voice_chip &= ~bit;
    ctr_voice_fresh |= bit;
}

/* The sequencer's instruments: complete in memory before the note. */
void ctr_voice_keep(int ch)
{
    if (ch >= 0 && ch < BW_SNDHW_CHANNELS) ctr_voice_stable |= 1u << ch;
}

static int ctr_voice_post(const CtrVoiceEvent *e)
{
    const u32 head = ctr_voice.head;
    if (head - ctr_voice.tail >= CTR_VOICE_RING) return 0;
    ctr_voice.event[head % CTR_VOICE_RING] = *e;
    __atomic_store_n(&ctr_voice.head, head + 1, __ATOMIC_RELEASE);
    return 1;
}

static int ctr_wave_idle(const CtrWave *w)
{
    return w->w.taken == __atomic_load_n(&w->w.given, __ATOMIC_ACQUIRE) &&
           ctr_voice.ticks - w->w.last >= CTR_VOICE_HOLD;
}

/* The bank loader reuses addresses. Sample the source on every note. */
static u32 ctr_wave_mark(const u8 *src, size_t bytes)
{
    u32 mark = 2166136261u, v;
    const size_t words = bytes / 4, step = words / 48 + 1;
    for (size_t i = 0; i < words; i += step) {
        memcpy(&v, src + i * 4, 4);
        mark = (mark ^ v) * 16777619u;
    }
    if (words) {
        memcpy(&v, src + (words - 1) * 4, 4);
        mark = (mark ^ v) * 16777619u;
    }
    return mark;
}

/* First fit between the waves in the arena, dropping the longest unused
 * one until there is room. A wave the DSP may still read never moves. */
static CtrWave *ctr_wave_room(u32 size)
{
    if (size > ctr_voice.bytes / 2) return NULL;
    for (;;) {
        CtrWave *slot = NULL, *old = NULL;
        for (int i = 0; i < CTR_WAVES; ++i) {
            CtrWave *w = ctr_wave + i;
            if (!w->size) { if (!slot) slot = w; }
            else if (ctr_wave_idle(w) && (!old || (s32)(w->used - old->used) < 0)) old = w;
        }
        if (slot) {
            u32 at = 0;
            for (int i = 0; i < CTR_WAVES;) {
                const CtrWave *w = ctr_wave + i++;
                if (w->size && at < w->at + w->size && w->at < at + size) {
                    at = w->at + w->size;
                    i = 0;
                }
            }
            if (at + size <= ctr_voice.bytes) {
                slot->at = at;
                return slot;
            }
        }
        if (!old) return NULL;
        old->size = 0;
        ++ctr_voice_stats.evicted;
    }
}

static void ctr_wave_decode(CtrWave *w, const Chan *c, u32 total)
{
    u8 *base = ctr_voice.arena + w->at;
    const u32 n = w->samples;
    if (w->w.pcm8) {
        s8 *out = (s8 *)base;
        if (c->format == BW_SNDHW_FMT_PCM8) memcpy(out, c->src, n);
        else {
            Chan noise = *c;
            noise.lfsr = 0x7fff;
            noise.out = PSG_HIGH;
            for (u32 i = 0; i < n; ++i) {
                out[i] = noise.out < 0 ? -127 : 127;
                chan_tick(&noise, 1);
            }
        }
    } else {
        s16 *out = (s16 *)base;
        if (c->format == BW_SNDHW_FMT_PCM16)
            for (u32 i = 0; i < n; ++i) out[i] = (s16)bw_rd16(c->src + 2 * i);
        else if (c->format == BW_SNDHW_FMT_PSG) {
            Chan square = *c;
            for (u32 i = 0; i < n; ++i) {
                square.step = i & 7;
                out[i] = (s16)psg_level(&square);
            }
        } else {
            CtrAdpcm d = {c->src + 4, 0, 0, 0};
            if (!g_adpcm_ready) adpcm_tables();
            if (!ctr_adpcm_ready) ctr_adpcm_init();
            d.pcm = (s16)bw_rd16(c->src);
            d.row = (u32)clampi(c->src[2], 0, 88) << 4;
            const u8 *src = d.data;
            u32 i = 0;
            for (; i + 2 <= n; i += 2) {
                out[i] = (s16)ctr_adpcm_pair(&d, *src++);
                out[i + 1] = (s16)d.pcm;
            }
            if (i < n) {
                ctr_adpcm_nibble(&d, *src & 15);
                out[i] = (s16)d.pcm;
            }
        }
    }
    /* The loop gets its own aligned copy, long enough that no DSP frame
     * runs through it more than a few times. */
    if (w->w.loop) {
        const u32 unit = w->w.pcm8 ? 1 : 2, from = w->start, len = n - from;
        for (u32 done = 0; done < w->w.loop; done += len)
            memcpy(base + (w->w.loop_at + done) * unit, base + from * unit, len * unit);
    }
    if (ctr_voice_flush) ctr_voice_flush(base, total);
    ctr_voice_stats.samples += n;
}

static CtrWave *ctr_wave_find(const Chan *c)
{
    const int psg = c->format == BW_SNDHW_FMT_PSG, noise = psg && c->duty < 0;
    CtrWave key = {0};
    key.format = (u32)c->format;
    if (psg) {
        key.src = (const u8 *)(uintptr_t)(c->duty + 2);
        key.samples = noise ? 32767 : 8;
    } else {
        key.src = c->src;
        key.samples = c->n_samples;
        key.bytes = c->format == BW_SNDHW_FMT_PCM8 ? c->n_samples :
                    c->format == BW_SNDHW_FMT_PCM16 ? 2 * c->n_samples :
                    4 + (c->n_samples + 1) / 2;
        key.mark = ctr_wave_mark(c->src, key.bytes);
    }
    key.start = !psg && c->repeat == BW_SNDHW_REPEAT_ONESHOT ? ~0u : c->loop_start;
    ++ctr_wave_clock;
    for (int i = 0; i < CTR_WAVES; ++i) {
        CtrWave *w = ctr_wave + i;
        if (w->size && w->src == key.src && w->format == key.format && w->samples == key.samples &&
            w->start == key.start && w->mark == key.mark) {
            w->used = ctr_wave_clock;
            ++ctr_voice_stats.kept;
            return w;
        }
    }
    key.w.pcm8 = noise || c->format == BW_SNDHW_FMT_PCM8;
    const u32 unit = key.w.pcm8 ? 1 : 2;
    u32 total = key.samples;
    key.w.intro = key.samples;
    if (key.start != ~0u) {
        const u32 len = key.samples - key.start;
        const u32 pad = CTR_WAVE_ALIGN / unit;
        if (!len) return NULL;
        key.w.intro = key.start;
        key.w.loop = len < CTR_WAVE_LOOP ? (CTR_WAVE_LOOP + len - 1) / len * len : len;
        /* A sample that loops from the start needs no second copy. */
        if (key.start || key.w.loop != len) {
            key.w.loop_at = (key.samples + pad - 1) & ~(pad - 1);
            total = key.w.loop_at + key.w.loop;
        }
    }
    total = (total * unit + CTR_WAVE_ALIGN - 1) & ~(u32)(CTR_WAVE_ALIGN - 1);
    CtrWave *w = ctr_wave_room(total);
    if (!w) return NULL;
    key.at = w->at;
    key.size = total;
    key.used = ctr_wave_clock;
    key.w.data = ctr_voice.arena + key.at;
    *w = key;
    w->w.last = ctr_voice.ticks - CTR_VOICE_HOLD;
    ctr_wave_decode(w, c, total);
    return w;
}

/* Rebuild what the CPU mixer needs at the channel's current position. */
static void ctr_voice_restore(Chan *c)
{
    const u32 pos = c->pos;
    if (c->format == BW_SNDHW_FMT_PSG) {
        if (c->duty >= 0) {
            c->pos = 0;
            c->step = pos & 7;
            c->out = psg_level(c);
        } else {
            const u64 acc = c->acc;
            reset_state(c);
            c->out = PSG_HIGH;
            c->acc = acc;
            chan_tick(c, pos);
        }
        return;
    }
    const u64 acc = c->acc;
    reset_state(c);
    c->acc = acc;
    c->pos = pos;
    c->out = sample_at(c, pos);
}

/* Take every voice back. The events date from this block, the CPU mix does
 * too, so the change is seamless to within a DSP frame. */
static void ctr_voice_leave(u32 mask)
{
    for (u32 bits = mask & ctr_voice_chip; bits; bits &= bits - 1) {
        const int i = __builtin_ctz(bits);
        if (g_hw.ch[i].busy) {
            ctr_voice_restore(&g_hw.ch[i]);
            ++ctr_voice_stats.moved;
        }
        ctr_voice_chip &= ~(1u << i);
    }
}

static void ctr_voice_stop(u32 mask)
{
    for (u32 bits = mask & ctr_voice_sent; bits; bits &= bits - 1) {
        const int i = __builtin_ctz(bits);
        const CtrVoiceEvent e = {.time = ctr_voice.time, .channel = (uint8_t)i, .kind = CTR_VOICE_STOP};
        if (!ctr_voice.ready || ctr_voice_post(&e)) ctr_voice_sent &= ~(1u << i);
    }
}

/* Settle who plays what for the coming block. Returns the chip's voices. */
static u32 ctr_voice_block(const s16 *out)
{
    const int usable = out && ctr_voice.ready && ctr_voice_mode && !g_hw.cap[0].busy && !g_hw.cap[1].busy &&
        !g_hw.surround && !g_hw.out_left && !g_hw.out_right && !g_hw.bypass1 && !g_hw.bypass3;
    if (!usable) {
        ctr_voice_leave(~0u);
        ctr_voice_stop(~0u);
        ctr_voice_fresh = 0;
        return 0;
    }
    for (u32 bits = ctr_voice_fresh | ctr_voice_chip | ctr_voice_sent; bits; bits &= bits - 1) {
        const int i = __builtin_ctz(bits);
        const u32 bit = 1u << i;
        Chan *c = &g_hw.ch[i];
        const int pan = g_hw.master_pan >= 0 ? g_hw.master_pan : c->pan;
        const int fresh = (ctr_voice_fresh & bit) != 0;
        /* 2^21 as in the CPU mix. The divider is 0, 1, 2 or 4 bits. */
        const float scale = (float)(c->volume * g_hw.master) /
            (float)(1u << (21 + (c->shift == 3 ? 4 : c->shift)));
        CtrVoiceEvent e = {.time = ctr_voice.time, .channel = (uint8_t)i,
            .left = scale * (float)(128 - pan), .right = scale * (float)pan};
        ctr_voice_fresh &= ~bit;
        /* Three source samples per output sample is as far as the chip is
         * asked to go. Slides may cross that in the middle of a note. */
        const int plays = c->busy && !c->hold && c->timer > BW_SNDHW_CLOCK / (3 * BW_AUDIO_RATE);
        if (fresh && plays && (c->format == BW_SNDHW_FMT_PSG || (ctr_voice_stable & bit))) {
            CtrWave *w = ctr_wave_find(c);
            if (w) {
                e.kind = CTR_VOICE_START;
                e.wave = &w->w;
                e.rate = (float)BW_SNDHW_CLOCK / (float)c->timer;
                ++w->w.taken;
                if (ctr_voice_post(&e)) {
                    ++ctr_voice_stats.starts;
                    ctr_voice_chip |= bit;
                    ctr_voice_sent |= bit;
                    ctr_sent[i].wave = w;
                    ctr_sent[i].timer = c->timer;
                    ctr_sent[i].gain = c->volume | c->shift << 8 | g_hw.master << 16;
                    ctr_sent[i].pan = pan;
                    continue;
                }
                --w->w.taken;
            }
            ++ctr_voice_stats.full;
        }
        if (!(ctr_voice_chip & bit) || !plays) {
            ctr_voice_leave(bit);
            ctr_voice_stop(bit);
            continue;
        }
        const int level = c->volume | c->shift << 8 | g_hw.master << 16;
        if (ctr_sent[i].timer != c->timer || ctr_sent[i].gain != level || ctr_sent[i].pan != pan) {
            e.kind = CTR_VOICE_SET;
            e.rate = (float)BW_SNDHW_CLOCK / (float)c->timer;
            if (ctr_voice_post(&e)) {
                ctr_sent[i].timer = c->timer;
                ctr_sent[i].gain = level;
                ctr_sent[i].pan = pan;
            }
        }
    }
    return ctr_voice_chip;
}

/* The channel's clock without its samples: chan_tick's end and loop rules. */
static void ctr_voice_advance(u32 chip, u32 frames)
{
    for (u32 bits = chip; bits; bits &= bits - 1) {
        Chan *c = &g_hw.ch[__builtin_ctz(bits)];
        const u64 time = c->acc + c->inc * frames;
        const u32 ticks = (u32)(time >> 32);
        ctr_voice_stats.chip += frames;
        c->acc = (u32)time;
        if (c->format == BW_SNDHW_FMT_PSG) {
            c->pos = (c->pos + ticks) % (c->duty < 0 ? 32767u : 8u);
            continue;
        }
        u32 pos = c->pos + ticks;
        if (pos >= c->n_samples) {
            if (c->repeat == BW_SNDHW_REPEAT_ONESHOT) {
                c->pos = c->n_samples - 1;
                c->ended = 1;
                c->busy = 0;
                c->out = 0;
                continue;
            }
            pos = c->loop_start + (pos - c->n_samples) % (c->n_samples - c->loop_start);
        }
        c->pos = pos;
    }
}

/* SND_InvalidateWaveData: the bytes are about to change or go away. */
void ctr_voice_invalidate(uintptr_t lo, uintptr_t hi)
{
    for (int i = 0; i < CTR_WAVES; ++i) {
        CtrWave *w = ctr_wave + i;
        if (w->size && w->bytes && (uintptr_t)w->src < hi && lo < (uintptr_t)w->src + w->bytes)
            w->src = NULL;      /* no note finds it again; it ages out     */
    }
}

/* The output closed: nothing reads the arena any more. */
void ctr_voice_forget(void)
{
    memset(ctr_wave, 0, sizeof ctr_wave);
}
