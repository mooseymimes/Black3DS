/* The consumer side of system/soundfast/voices.h: DS voices on NDSP
 * channels 1-16. The callback runs on NDSP's thread just before it sends the
 * channel changes of the coming DSP frame, so an event lands within 5 ms of
 * where the CPU mix would have put it. Channel 0 carries that mix and stays
 * the clock for both, so nothing drifts when the game runs late. */
#include "system/soundfast/voices.h"

#ifndef VOICE_LEAD
#define VOICE_LEAD 240      /* a DSP frame in flight, and half of one to round */
#endif
enum { VOICES = 16, VOICE_STALL = 20, VOICE_BYTES = 768 * 1024 };
static u32 wave_time[COUNT];            /* output frame each chunk starts at */
static volatile u32 voice_end;          /* output frame after the last chunk */
static struct { CtrVoiceWave *wave; ndspWaveBuf buf[2]; } voice_slot[VOICES];
static unsigned voice_idle;

void ctr_voice_flush(const void *data, u32 bytes)
{
    DSP_FlushDataCache(data, bytes);
}

/* The output frame the main stream has reached. */
static u32 voice_clock(void)
{
    u32 first = voice_end;
    bool queued = false;
    for (unsigned i = 0; i < COUNT; ++i) {
        const u8 state = *(volatile u8 *)&waves[i].status;
        if (state == NDSP_WBUF_PLAYING) {
            voice_idle = 0;
            return wave_time[i] + ndspChnGetSamplePos(0);
        }
        if (state == NDSP_WBUF_QUEUED) {
            queued = true;
            if ((s32)(wave_time[i] - first) < 0) first = wave_time[i];
        }
    }
    if (queued) voice_idle = 0;
    else if (voice_idle <= VOICE_STALL) ++voice_idle;
    return first;
}

static void voice_drop(unsigned i)
{
    CtrVoiceWave *w = voice_slot[i].wave;
    if (!w) return;
    ndspChnWaveBufClear(1 + i);
    voice_slot[i].wave = NULL;
    w->last = ctr_voice.ticks;
    __atomic_store_n(&w->given, w->given + 1, __ATOMIC_RELEASE);
}

static void voice_start(unsigned i, CtrVoiceWave *w)
{
    voice_slot[i].wave = w;
    ndspChnSetFormat(1 + i, w->pcm8 ? NDSP_FORMAT_MONO_PCM8 : NDSP_FORMAT_MONO_PCM16);
    ndspWaveBuf *buf = voice_slot[i].buf;
    const u32 unit = w->pcm8 ? 1 : 2;
    if (w->intro) {
        buf->data_vaddr = w->data;
        buf->nsamples = w->intro;
        buf->looping = false;
        ndspChnWaveBufAdd(1 + i, buf);
        ++buf;
    }
    if (w->loop) {
        buf->data_vaddr = (u8 *)w->data + w->loop_at * unit;
        buf->nsamples = w->loop;
        buf->looping = true;
        ndspChnWaveBufAdd(1 + i, buf);
    }
}

static void voice_callback(void *unused)
{
    (void)unused;
    ++ctr_voice.ticks;
    const bool was = voice_idle > VOICE_STALL;
    const u32 due = voice_clock() + VOICE_LEAD;
    const bool stalled = voice_idle > VOICE_STALL;
    /* A long load drains the stream. Hold the notes until it resumes. */
    if (was != stalled)
        for (unsigned i = 0; i < VOICES; ++i) ndspChnSetPaused(1 + i, stalled);
    u32 tail = ctr_voice.tail;
    const u32 head = __atomic_load_n(&ctr_voice.head, __ATOMIC_ACQUIRE);
    for (; tail != head; ++tail) {
        const CtrVoiceEvent *e = &ctr_voice.event[tail % CTR_VOICE_RING];
        if ((s32)(e->time - due) > 0) break;
        const unsigned i = e->channel;
        if (e->kind != CTR_VOICE_SET) voice_drop(i);
        if (e->kind == CTR_VOICE_STOP) continue;
        float mix[12] = {e->left, e->right};
        ndspChnSetMix(1 + i, mix);
        ndspChnSetRate(1 + i, e->rate);
        if (e->kind == CTR_VOICE_START) voice_start(i, e->wave);
    }
    __atomic_store_n(&ctr_voice.tail, tail, __ATOMIC_RELEASE);
}

/* Around each chunk of the main stream, on the game's thread. */
static void voice_mixing(unsigned i) { wave_time[i] = ctr_voice.time; }
static void voice_queued(void) { voice_end = ctr_voice.time; }

static void voice_close(void)
{
    extern void ctr_voice_forget(void);
    ctr_voice.ready = 0;
    ndspSetCallback(NULL, NULL);
    ndspExit();                         /* joins NDSP's thread */
    ctr_voice.head = ctr_voice.tail = 0;
    memset(voice_slot, 0, sizeof voice_slot);
    ctr_voice_forget();
    linearFree(ctr_voice.arena);
    ctr_voice.arena = NULL;
}

static void voice_open(void)
{
    extern int access(const char *, int);
    if (!access("oldsound", 0)) ctr_voice_mode = 0;
    /* Leave the GPU's texture reserve alone. Less room just means more
     * notes decoded again, or left to the CPU. */
    for (u32 bytes = VOICE_BYTES; bytes >= VOICE_BYTES / 4; bytes -= VOICE_BYTES / 4) {
        if (linearSpaceFree() < bytes + 1024 * 1024) continue;
        ctr_voice.arena = linearMemAlign(bytes, 128);
        if (ctr_voice.arena) {
            ctr_voice.bytes = bytes;
            break;
        }
    }
    if (!ctr_voice.arena) return;
    for (int i = 1; i <= VOICES; ++i) {
        ndspChnReset(i);
        ndspChnSetInterp(i, NDSP_INTERP_NONE);  /* the DS holds each sample */
    }
    ndspSetCallback(voice_callback, NULL);
    ctr_voice.ready = 1;
}
