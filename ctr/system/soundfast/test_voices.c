/* The user's own songs through both paths: every voice on the CPU, then on a
 * model of NDSP that runs the real callback. The sequencer, channel status
 * and clocks must match exactly; the sound must match up to a DSP frame. */
#define main eidos_sound_tests
#include "test_snd.c"
#undef main
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include "system/soundfast/voices.h"

/* ---- a small NDSP: 24 channels, 160-frame DSP blocks, no filter ---- */
enum { NDSP_WBUF_FREE, NDSP_WBUF_QUEUED, NDSP_WBUF_PLAYING, NDSP_WBUF_DONE };
enum { NDSP_FORMAT_MONO_PCM8 = 4, NDSP_FORMAT_MONO_PCM16, NDSP_FORMAT_STEREO_PCM16, NDSP_INTERP_NONE = 2 };
typedef struct ndspWaveBuf {
    union { const void *data_vaddr; s16 *data_pcm16; };
    u32 nsamples; bool looping; u8 status; struct ndspWaveBuf *next;
} ndspWaveBuf;
static struct { ndspWaveBuf *buf; float mix[12], rate; int fmt; double pos; bool paused; } chip[24];
static u8 *heap; static u32 heap_bytes, flushed;
static float peak_ratio; static unsigned rates[9]; static unsigned played, wraps_max;
static void ndspChnSetFormat(int i, int f) { chip[i].fmt = f; }
static void ndspChnSetMix(int i, float *m) { memcpy(chip[i].mix, m, 48); }
static void ndspChnSetRate(int i, float r) { chip[i].rate = r; if (r > peak_ratio) peak_ratio = r; }
static void ndspChnSetInterp(int i, int f) { assert(i && f == 2); }
static void ndspChnReset(int i) { memset(&chip[i], 0, sizeof chip[i]); }
static void ndspChnSetPaused(int i, bool p) { chip[i].paused = p; }
static u32 ndspChnGetSamplePos(int i) { return (u32)chip[i].pos; }
static void ndspChnWaveBufClear(int i) {
    for (ndspWaveBuf *b = chip[i].buf; b; b = b->next) b->status = NDSP_WBUF_DONE;
    chip[i].buf = NULL; chip[i].pos = 0;
}
static void ndspChnWaveBufAdd(int i, ndspWaveBuf *b) {
    assert(b->nsamples && b->status != NDSP_WBUF_QUEUED && b->status != NDSP_WBUF_PLAYING);
    const u32 unit = chip[i].fmt == NDSP_FORMAT_MONO_PCM8 ? 1 : chip[i].fmt == NDSP_FORMAT_MONO_PCM16 ? 2 : 4;
    if (i) {
        assert(!((uintptr_t)b->data_vaddr & 31));
        assert((u8 *)b->data_vaddr >= heap && (u8 *)b->data_vaddr + b->nsamples * unit <= heap + heap_bytes);
    }
    b->next = NULL; b->status = NDSP_WBUF_QUEUED;
    ndspWaveBuf **p = &chip[i].buf; while (*p) p = &(*p)->next; *p = b;
}
static void (*callback)(void *);
static void ndspSetCallback(void (*f)(void *), void *p) { (void)p; callback = f; }
static void ndspExit(void) {}
static void DSP_FlushDataCache(const void *p, u32 n) { (void)p; flushed += n; }
static u32 linearSpaceFree(void) { return 1024 * 1024 + heap_bytes; }
static void *linearMemAlign(u32 n, u32 a) { assert(n == heap_bytes); heap = aligned_alloc(a, n); return heap; }
static void linearFree(void *p) { free(p); }

enum { CHUNK = 256, COUNT = 9 };
static ndspWaveBuf waves[COUNT];
/* The model applies events in the block that is about to play. */
#ifndef VOICE_LEAD
#define VOICE_LEAD 80
#endif
#include "present/voice.inc"

/* One DSP block. `solo` leaves the CPU's stream out of the sum. */
static void dsp(float *out)
{
    memset(out, 0, 160 * 2 * sizeof *out);
    for (int i = 0; i < 24; ++i) {
        const float step = chip[i].rate / 32728.498f;
        unsigned wraps = 0;
        if (chip[i].paused) continue;
        for (int f = 0; f < 160 && chip[i].buf; ++f) {
            ndspWaveBuf *b = chip[i].buf;
            b->status = NDSP_WBUF_PLAYING;
            const u32 at = (u32)chip[i].pos;
            float l, r;
            if (chip[i].fmt == NDSP_FORMAT_STEREO_PCM16) { l = b->data_pcm16[2*at]; r = b->data_pcm16[2*at+1]; }
            else l = r = chip[i].fmt == NDSP_FORMAT_MONO_PCM8 ? ((const s8 *)b->data_vaddr)[at] * 256.f : b->data_pcm16[at];
            out[2*f] += l * chip[i].mix[0]; out[2*f+1] += r * chip[i].mix[1];
            chip[i].pos += step;
            while (chip[i].buf && chip[i].pos >= chip[i].buf->nsamples) {
                ndspWaveBuf *c = chip[i].buf;
                chip[i].pos -= c->nsamples;
                ++wraps;
                if (c->looping) continue;
                c->status = NDSP_WBUF_DONE;
                chip[i].buf = c->next;
                if (!chip[i].buf) chip[i].pos = 0;
                else chip[i].buf->status = NDSP_WBUF_PLAYING;
            }
        }
        if (wraps > wraps_max) wraps_max = wraps;
        if (i && chip[i].buf) { ++played; ++rates[step > 4 ? 8 : (int)(step * 2)]; }
    }
}

/* Everything the game can see of the sound driver. */
static u64 hash(u64 h, const void *p, size_t n)
{
    for (const u8 *b = p; n; --n) h = (h ^ *b++) * 1099511628211ull;
    return h;
}
static u64 state(u64 h)
{
    for (int i = 0; i < 16; ++i) { u32 v[2] = {bw_snd_channel_cnt(i), bw_snd_channel_timer(i)}; h = hash(h, v, 8); }
    h = hash(h, &g_sw->playerStatus, sizeof g_sw->playerStatus);
    h = hash(h, &g_sw->channelStatus, sizeof g_sw->channelStatus);
    return hash(h, g_sw->player, sizeof g_sw->player);
}

static s16 stream[COUNT][2 * CHUNK];
static double envelope_error(const float *a, const float *b, u32 n, double *level)
{
    /* energy in 20 ms windows, both sides: ignores phase, sees any missing,
     * extra, wrongly loud or wrongly placed note */
    double err = 0, sum = 0;
    for (u32 at = 0; at + 640 <= n; at += 640)
        for (int side = 0; side < 2; ++side) {
            double x = 0, y = 0;
            for (u32 i = 0; i < 640; ++i) { const double p = a[2*(at+i)+side], q = b[2*(at+i)+side]; x += p*p; y += q*q; }
            x = sqrt(x / 640); y = sqrt(y / 640);
            err += (x - y) * (x - y); sum += x * x;
        }
    *level = sqrt(sum);
    return sum ? sqrt(err / sum) : err ? 1 : 0;
}

/* mode 0 CPU, 1 chip, 2 switching every few chunks */
static u64 play(BwSdat *sd, u32 id, u32 frames, int mode, float *out, unsigned late)
{
    Loaded l;
    boot(); bind_shared();
    assert(load_real(sd, id, &l) == 0);
    ctr_voice_mode = mode != 0;
    if (callback) voice_close();
    memset(chip, 0, sizeof chip);
    memset(waves, 0, sizeof waves);
    ctr_voice.time = 0; voice_end = 0; voice_idle = 0;
    chip[0].fmt = NDSP_FORMAT_STEREO_PCM16; chip[0].rate = 32768; chip[0].mix[0] = chip[0].mix[1] = 1;
    for (int i = 0; i < COUNT; ++i) { waves[i].data_pcm16 = stream[i]; waves[i].nsamples = CHUNK; }
    voice_open();
    memset(&ctr_voice_stats, 0, sizeof ctr_voice_stats);
    send_real(BW_SND_CMD_START_SEQ, 0, &l);
    u64 h = 14695981039346656037ull;
    unsigned next = 0, chunks = 0, block = 0;
    for (u32 f = 0; f < frames; f += 160, ++block) {
        /* the game's thread refills whatever has drained, every 2-6 blocks */
        if (block % late == 0)
            for (int k = 0; k < COUNT; ++k) {
                if (waves[next].status == NDSP_WBUF_QUEUED || waves[next].status == NDSP_WBUF_PLAYING) break;
                if (mode == 2 && !(chunks % 37)) ctr_voice_mode = !ctr_voice_mode;
                voice_mixing(next);
                bw_snd_render(stream[next], CHUNK);
                bw_arm7_step();
                if (chunks < frames / CHUNK - 12) h = state(h);
                ndspChnWaveBufAdd(0, &waves[next]);
                voice_queued();
                next = (next + 1) % COUNT; ++chunks;
            }
        callback(NULL);
        dsp(out + 2 * f);
    }
    return h;
}

int main(int argc, char **argv)
{
    assert(argc >= 4);
    bw_set_data_root(argv[1]);
    char path[1024]; snprintf(path, sizeof path, "%s/wb_sound_data.sdat", argv[1]);
    BwSdat sd; assert(bw_sdat_load(&sd, path) == 0);
    const unsigned part = atoi(argv[2]), parts = atoi(argv[3]);
    heap_bytes = argc > 4 ? atoi(argv[4]) * 1024 : 1024 * 1024;
    const u32 frames = 32768 * (argc > 5 ? atoi(argv[5]) : 20) / 160 * 160;
    float *cpu = malloc(frames * 8), *dsped = malloc(frames * 8);
    unsigned songs = 0; double worst = 0, quiet = 1, loudest = 1; int bad = 0;
    for (u32 id = 0; id < 3000; ++id) {
        const char *name = bw_sdat_name(&sd, BW_SDAT_SEQ, id);
        Loaded l;
        if (id % parts != part || !name) continue;
        boot(); bind_shared();
        if (load_real(&sd, id, &l) != 0) continue;
        const int bgm = strstr(name, "BGM") != NULL;
        const u32 n = bgm ? frames : 32768 * 3 / 160 * 160;
        const u64 a = play(&sd, id, n, 0, cpu, 3);
        assert(!ctr_voice_stats.chip);
        const u64 b = play(&sd, id, n, 1, dsped, 2 + id % 5);
        const CtrVoiceStats s = ctr_voice_stats;
        double level; const double e = envelope_error(cpu, dsped, n, &level);
        double p = 0, q = 0;
        for (u32 i = 0; i < 2 * n; ++i) { p += (double)cpu[i] * cpu[i]; q += (double)dsped[i] * dsped[i]; }
        if (level > 200) {
            const double loud = sqrt(q / p);
            if (loud < quiet) quiet = loud;
            if (loud > loudest) loudest = loud;
            if (loud < .85 || loud > 1.15) { printf("LEVEL %s %.3f\n", name, loud); bad |= bgm; }
        }
        const u64 c = play(&sd, id, n, 2, dsped, 3);
        double e2 = envelope_error(cpu, dsped, n, &level);
        if (a != b || a != c) { printf("STATE %s\n", name); bad = 1; }
        if (level > 200 && (e > 0.25 || e2 > 0.25)) { printf("SOUND %s %.3f switching %.3f\n", name, e, e2); }
        if (level > 200 && e > worst) worst = e;
        if (bgm || s.full) printf("%-30s err %.3f/%.3f chip %u cpu %u notes %u kept %u decoded %uK evicted %u refused %u\n", name, e, e2,
            s.chip / 32768, s.cpu / 32768, s.starts, s.kept, s.samples / 1024, s.evicted, s.full);
        ++songs;
    }
    printf("level %.3f to %.3f, ", quiet, loudest);
    printf("rate/2 histogram"); for (int i = 0; i < 9; ++i) printf(" %.2f%%", 100. * rates[i] / played);
    printf("\n%u songs, worst %.3f, highest rate %.0f, wraps %u, %s\n", songs, worst, peak_ratio, wraps_max, bad ? "FAILED" : "state exact");
    return bad;
}
