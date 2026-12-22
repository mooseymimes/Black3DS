/* Differential test for PCM,ADPCM,PSG,noise,capture and timer state.
 * The hardware state and input memory are restored before each comparison. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "snd_hw.c"

static s16 source[16][2048], before[16][2048], expected[16][2048];
static u32 seed = 77, runs, total;
static u32 random_word(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static void compare(u32 frames, int output)
{
    s16 ref[2048], got[2048];
    assert(frames <= 1000);
    memset(ref, 0x91, sizeof ref);
    memcpy(got, ref, sizeof ref);
    __typeof__(g_hw) initial, result;
    memcpy(&initial, &g_hw, sizeof g_hw);
    memcpy(before, source, sizeof source);
    ctr_mix_reference(output == 2 ? source[0] + 2 : output ? ref : NULL, frames);
    memcpy(&result, &g_hw, sizeof g_hw);
    memcpy(expected, source, sizeof source);
    memcpy(&g_hw, &initial, sizeof g_hw);
    memcpy(source, before, sizeof source);
    bw_sndhw_mix(output == 2 ? source[0] + 2 : output ? got : NULL, frames);
    if (memcmp(ref, got, sizeof ref) || memcmp(&result, &g_hw, sizeof g_hw) ||
        memcmp(source, expected, sizeof source)) {
        fprintf(stderr, "Diverged at mix %u, %u frames, output %d\n", runs, frames, output);
        exit(1);
    }
    ++runs;
    total += frames;
}

static void configure(int i, unsigned trial)
{
    const u32 timer[] = {0, 127, 255, 375, 510, 511, 512, 513, 922, 2048, 65535};
    int vol = random_word() & 127, shift = random_word() & 3, pan = random_word() & 127;
    u32 t = timer[random_word() % (sizeof timer / sizeof timer[0])];
    if (i >= 8 && trial % 3 == 0) {
        if (i < 14) bw_sndhw_setup_psg(i, random_word() & 7, vol, shift, t, pan);
        else bw_sndhw_setup_noise(i, vol, shift, t, pan);
    } else {
        u32 pnt = random_word() % 9, len = 2 + random_word() % 64;
        size_t bytes = trial % 4 == 0 ? 0 : (random_word() % 278 + 1);
        bw_sndhw_setup_pcm(i, (i + trial) % 3, source[i], bytes, random_word() & 3,
                           pnt, len, vol, shift, t, pan);
    }
    bw_sndhw_set_hold(i, random_word() & 1);
    bw_sndhw_start(i);
}

/* Check selection as well as sample/state equality. On fallback no voice
 * may have advanced, even if only the last one caused the rejection. */
static void compare_adpcm(u32 frames, int fast)
{
    s16 out[CTR_AUDIO_BLOCK * 2];
    __typeof__(g_hw) initial;
    assert(frames <= CTR_AUDIO_BLOCK);
    memcpy(&initial, &g_hw, sizeof g_hw);
    assert(ctr_adpcm_block(out, frames, 0) == fast);
    if (!fast) assert(!memcmp(&initial, &g_hw, sizeof g_hw));
    memcpy(&g_hw, &initial, sizeof g_hw);
    compare(frames, 1);
}

static void test_adpcm_blocks(void)
{
    static const u32 timers[] = {0, 127, 255, 511, 512, 513, 720, 65535};
    for (u32 trial = 0; trial < 64; ++trial) {
        bw_sndhw_reset();
        for (int i = 0; i < 16; ++i) {
            source[i][0] = (s16)(random_word() % 65535 - 32767);
            source[i][1] = random_word() % 89;
            source[i][2] = (s16)random_word();
            bw_sndhw_setup_pcm(i, BW_SNDHW_FMT_ADPCM, source[i], sizeof source[i],
                               1, 1, 1023, random_word() & 31, random_word() & 3,
                               timers[(trial + i) & 7], random_word() & 127);
            bw_sndhw_start(i);
        }
        bw_sndhw_set_master_pan(trial & 1 ? (int)(random_word() & 127) : -1);
        compare_adpcm(1, 1);
        compare_adpcm(171, 1);
        compare_adpcm(192, 1);
        for (int i = 0; i < 16; ++i) bw_sndhw_set_volume(i, 127, 0);
        bw_sndhw_set_master_pan(0);
        compare_adpcm(171, 0);
    }
    bw_sndhw_reset();
    source[0][0] = -32768;
    source[0][1] = source[0][2] = 0;
    bw_sndhw_setup_pcm(0, BW_SNDHW_FMT_ADPCM, source[0], sizeof source[0],
                       1, 2, 3, 127, 0, 511, 63);
    bw_sndhw_start(0);
    compare_adpcm(1, 0); /* zero delta on the minimum header */
    source[0][0] = 0;
    bw_sndhw_start(0);
    compare_adpcm(7, 1);
    compare_adpcm(1, 0); /* record the loop state at sample 8 */
    compare_adpcm(23, 1);
    compare_adpcm(1, 0); /* wrap at sample 32 */
    compare_adpcm(8, 1);
}

/* Hit both sides of each timer specialization, including a carry on the
 * very last sample. Use exact 32.32 values as well as the real timer
 * register rates exercised above. Compare decoder, phase and PCM state. */
static void test_adpcm_rates(void)
{
    const u64 tick = 1ull << 32;
    const u64 rates[] = {0, 1, tick/3, tick-1, tick, tick+1, tick+tick/3,
                         2*tick-1, 2*tick, 2*tick+1, 5*tick};
    const u32 phases[] = {0, 1, CTR_AUDIO_BLOCK-1, CTR_AUDIO_BLOCK, ~0u, ~0u-CTR_AUDIO_BLOCK+1};
    for (unsigned r=0; r<sizeof rates/sizeof *rates; ++r) {
        for (unsigned p=0; p<sizeof phases/sizeof *phases; ++p) {
            bw_sndhw_reset();
            for (int i=0; i<16; ++i) {
                source[i][0] = i & 1 ? 32767 : -32767;
                source[i][1] = 88;
                /* Repeated maximum positive and negative deltas exercise
                 * the ADPCM clamp independently of PCM output clipping. */
                source[i][2] = i & 1 ? 0x77ff : (s16)0xff77;
                bw_sndhw_setup_pcm(i, BW_SNDHW_FMT_ADPCM, source[i], sizeof source[i],
                                   1, 1, 1023, i, i & 3, 512, 8*i);
                bw_sndhw_start(i);
                g_hw.ch[i].inc = rates[r];
                g_hw.ch[i].acc = phases[p];
            }
            compare_adpcm(CTR_AUDIO_BLOCK, 1);
            /* Route a one-sided output through the wide mixer. */
            bw_sndhw_set_output(1, 0, 0, 0);
            compare_adpcm(CTR_AUDIO_BLOCK, 0);
        }
    }
}

/* One fast lane must stay eligible across another channel's loop marker,
 * end, malformed header, hold, PCM or PSG event. The gain check must still
 * count the irregular voices even if they only play a single frame. */
static void test_mixed_blocks(void)
{
    for (unsigned t = 0; t < 32; ++t) {
        bw_sndhw_reset();
        for (int i = 0; i < 16; ++i) {
            source[i][0] = (s16)random_word();
            source[i][1] = random_word() % 89;
            if (i == 15) {
                source[i][0] = -32768;
                source[i][1] = source[i][2] = 0;
            }
            int format = i == 12 ? BW_SNDHW_FMT_PCM8 : i == 13 ? BW_SNDHW_FMT_PCM16 : BW_SNDHW_FMT_ADPCM;
            bw_sndhw_setup_pcm(i, format, source[i], sizeof source[i],
                               i == 11 ? BW_SNDHW_REPEAT_ONESHOT : 1,
                               i == 10 ? 2 : 1, i >= 10 ? 1 + t : 1023,
                               8 + i, i & 3, 510 + random_word() % 32, i * 8);
            if (i == 14) bw_sndhw_setup_noise(i, 8, 2, 600, 80);
            bw_sndhw_set_hold(i, i == 11 && (t & 1));
            bw_sndhw_start(i);
        }
        compare_adpcm(192, 1);
        compare(171, 1);
        compare(547, 1);
    }
    bw_sndhw_reset();
    for (int i = 0; i < 16; ++i) {
        bw_sndhw_setup_pcm(i, i ? BW_SNDHW_FMT_PCM16 : BW_SNDHW_FMT_ADPCM,
                           source[i], sizeof source[i], 1, 1, 1023, 127, 0, 512, 0);
        bw_sndhw_start(i);
    }
    compare_adpcm(192, 0);
}

#ifdef CTR_AUDIO_STAGE
/* Verify every byte split, both nibble alignments, no-tick blocks, the
 * full scratch capacity and the first timer above the staging limit. */
static void test_staged_ticks(void)
{
    for (u32 ticks = 0; ticks <= CTR_DECODE_LIMIT + 1; ++ticks) {
        for (unsigned odd = 0; odd < 2; ++odd) {
            bw_sndhw_reset();
            source[0][0] = (s16)(random_word() % 65535 - 32767);
            source[0][1] = random_word() % 89;
            bw_sndhw_setup_pcm(0, BW_SNDHW_FMT_ADPCM, source[0], sizeof source[0],
                               1, 1, 1023, 117, 1, 512, 63);
            bw_sndhw_start(0);
            Chan *c = &g_hw.ch[0];
            if (!odd) chan_tick(c, 1);
            c->inc = ((u64)ticks << 32) / CTR_AUDIO_BLOCK;
            c->acc = ~0u;
            assert((c->acc + c->inc * CTR_AUDIO_BLOCK) >> 32 == ticks);
            compare_adpcm(CTR_AUDIO_BLOCK, 1);
        }
    }
}
#endif

int main(void)
{
    /* A single long interrupt in each mode must not choose the policy.
     * Ignore a marginal win because the final reduction is extra work. */
    for (u32 ratio=60; ratio<=140; ratio+=10) {
        CtrAudioTrial t={0};
        for (unsigned i=0; i<CTR_TRIALS; ++i) {
            unsigned pair=((i+1)&2)!=0;
            unsigned work=(i%2 ? 1300 : 2300);
            u64 ticks=(u64)work*(pair ? ratio : 100);
            if (i<2) ticks*=1000;
            ctr_audio_sample(&t,pair,work,ticks);
        }
        assert(t.enabled==(ratio<85));
    }
    static const u32 frames[] = {0, 1, 2, 31, 170, 171, 191, 192, 193, 255, 256, 257, 547, 997};
    for (int ch = 0; ch < 16; ++ch) {
        for (u32 j = 0; j < 2048; ++j) source[ch][j] = (s16)random_word();
        /* ADPCM boundary header and a zero first delta. */
        source[ch][0] = -32768;
        source[ch][1] = (ch & 1) ? 88 : 0;
        source[ch][2] = 0;
    }
    for (unsigned i = 0; i < 256; ++i) {
        bw_sndhw_reset();
        for (int ch = 0; ch < 16; ++ch) configure(ch, i);
        bw_sndhw_set_output(i & 3, (i >> 2) & 3, i & 16, i & 32);
        bw_sndhw_set_master_pan(i & 64 ? (int)(i & 127) : -1);
        bw_sndhw_set_master_volume(random_word() & 127);
        for (u32 j = 0; j < sizeof frames / sizeof frames[0]; ++j) {
            int ch = (int)((i + j) % 16);
            bw_sndhw_set_timer(ch, random_word() % 1524);
            bw_sndhw_set_pan(ch, random_word() & 127);
            bw_sndhw_set_volume(ch, random_word() & 127, random_word() & 3);
            bw_sndhw_set_hold(ch, random_word() & 1);
            if ((j % 4) == 2) bw_sndhw_stop(ch);
            if ((j % 4) == 3) bw_sndhw_start(ch);
            compare(frames[j], (i + j) % 5 != 0);
        }
        if (i % 20 == 0) {
            bw_sndhw_set_timer(0, 1);
            compare(39, 1);
            bw_sndhw_set_surround_decay(111);
            compare(255, 1);
            bw_sndhw_set_surround_decay(0);
        }
    }
    /* Worst-case gain exceeds a signed 32-bit stereo accumulator. */
    bw_sndhw_reset();
    for (int i = 0; i < 16; ++i) {
        source[i][0] = -32768;
        source[i][1] = 32767;
        bw_sndhw_setup_pcm(i, 1, source[i], 4, 1, 0, 1, 127, 0, 513, 0);
        bw_sndhw_start(i);
    }
    compare(547, 1);
    bw_sndhw_set_master_pan(127);
    compare(547, 1);
    /* Explicit destination/source overlap and capture feedback. */
    bw_sndhw_setup_pcm(0, 1, source[0], 4096, 1, 0, 1024, 123, 0, 501, 9);
    bw_sndhw_start(0);
    compare(888, 2);
    for (int i = 0; i < 2; ++i) {
        bw_sndhw_setup_capture(i, i, source[i*2], 4096, 63, i, i, 1);
        bw_sndhw_capture_start(i);
    }
    compare(511, 1);
    compare(547, 0);
    test_adpcm_blocks();
    test_adpcm_rates();
    test_mixed_blocks();
#ifdef CTR_AUDIO_STAGE
    test_staged_ticks();
#endif
    printf("%u mixer calls and %u frames matched including all channel state\n", runs, total);
}
