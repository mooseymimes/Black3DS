/* From ctr/present: gcc -Itests -Wall -O2 tests/test.c -o /tmp/ctr-test
 * /tmp/ctr-test && /tmp/ctr-test no-dsp */
#include "../present.c"

static u8 top[256*192*4], bottom[256*192*4];
static u8 wide_l[320*192*4], wide_r[320*192*4];

static void generate(u8 *src, unsigned size, unsigned seed)
{
    for (unsigned i = 0; i < size; ++i)
        src[i] = (u8)((i * 17) ^ (i >> 8) ^ (i >> 16) ^ seed);
}

static void check(u32 *dst, const u8 *src, unsigned width, unsigned border)
{
    unsigned out = width * 5 / 4 + border * 2;
    for (unsigned y = 0; y < 240; ++y) {
        for (unsigned x = 0; x < out; ++x) {
            u32 expected = 0;
            if (x >= border && x < out - border) {
                unsigned sx = ((x - border)*2+1) * 2 / 5, sy = (y*2+1) * 2 / 5;
                const u8 *p = src + (sy * width + sx) * 4;
                expected = (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
            }
            assert(dst[x*240 + 239-y] == expected);
        }
    }
}

static void mix(short *samples, unsigned frames)
{
    assert(frames == CHUNK);
    samples[0] = (short)queue_count;
    samples[frames * 2 - 1] = 23;
}

/* Run only in an empty test directory with the "diagnostics" marker. */
static void check_dump(const char *name, const u8 *expected, size_t bytes)
{
    u8 buffer[320 * 192 * 4];
    FILE *fp = fopen(name, "rb");
    assert(fp && fread(buffer, 1, bytes, fp) == bytes && fgetc(fp) == EOF);
    assert(fclose(fp) == 0 && memcmp(buffer, expected, bytes) == 0);
}

static void check_diagnostics(void)
{
    unsigned scheduled = 0;
    CtrInput pad;
    for (unsigned i = 1; i <= 6300; ++i) {
        now += 2 * FRAME_TICKS; /* deliberately miss deadlines */
        assert(ctr_present_poll(&pad));
        assert(diag.enabled && diag.frame == i);
        if (diag.due) {
            ++scheduled;
            assert(!pad.skip);
            if (i == 60) ctr_present_draw(top, bottom, wide_l, wide_r);
        }
    }
    assert(scheduled == 16);
    check_dump("ctr-first-top.rgba", top, sizeof(top));
    check_dump("ctr-wide-bottom.rgba", bottom, sizeof(bottom));
    check_dump("ctr-stereo-left.rgba", wide_l, sizeof(wide_l));
    check_dump("ctr-000060-right.rgba", wide_r, sizeof(wide_r));
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "fps30")) {
        CtrInput pad;
        unsigned count = 0;
        now = 1;
        for (unsigned i=0; i<600; ++i) {
            keys = 1u << (i&1);
            assert(ctr_present_poll(&pad) && diag.half_rate && !diag.enabled);
            assert(pad.buttons==keys && pad.skip==!(i&1));
            if (!pad.skip) {
                ++count;
                ctr_present_draw(top,bottom,NULL,NULL);
            }
            now += FRAME_TICKS/4;
        }
        assert(count==300 && now >= 599*FRAME_TICKS && now < 600*FRAME_TICKS);
        for (unsigned phase=0; phase<4; ++phase) {
            /* Nonbattle effects alone must not switch to full refresh. */
            battle_overlays = (unsigned[]){2,7,0,7}[phase];
            unsigned shown=0;
            u64 t0 = now;
            for (unsigned i=0; i<300; ++i) {
                keys = 1u << (i&1);
                assert(ctr_present_poll(&pad) && pad.buttons==keys);
                assert(diag.battle == (battle_overlays==7));
                shown += !pad.skip;
                now += FRAME_TICKS/4;
            }
            assert(shown == (battle_overlays==7 ? 300 : 150));
            assert(now-t0 == 300*FRAME_TICKS);
        }
        unsigned consecutive=0;
        for (unsigned i=0; i<60; ++i) {
            now += 3*FRAME_TICKS;
            assert(ctr_present_poll(&pad));
            consecutive = pad.skip ? consecutive+1 : 0;
            assert(consecutive<=2);
        }
        puts("30/60 fps field and battle transitions, independent input and missed deadlines passed.");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "no-dsp")) {
        ndsp_result = -1;
        assert(!ctr_present_audio(mix, 32768));
        assert(!queue_count);
        return 0;
    }
    generate(top, sizeof(top), 1);
    generate(bottom, sizeof(bottom), 2);
    generate(wide_l, sizeof(wide_l), 3);
    generate(wide_r, sizeof(wide_r), 4);
    if (argc > 1 && !strcmp(argv[1], "diagnostics")) {
        check_diagnostics();
        return 0;
    }
    ctr_present_draw(top, bottom, wide_l, wide_r);
    assert(stereo && flushes == 1);
    check(frame_left, wide_l, 320, 0);
    check(frame_right, wide_r, 320, 0);
    check(frame_bottom[0], bottom, 256, 0);
    ctr_present_draw(top, bottom, NULL, NULL);
    assert(!stereo && flushes == 2);
    check(frame_left, top, 256, 40);
    check(frame_bottom[1], bottom, 256, 0);
    ctr_present_draw(top, bottom, wide_l, wide_l);
    assert(!stereo && flushes == 2 && left_flushes == 1 && !right_flushes);
    check(frame_left, wide_l, 320, 0);
    ctr_present_draw(top, bottom, wide_l, wide_r);
    assert(stereo && flushes == 2 && left_flushes == 2 && right_flushes == 1);
    /* In-place changes anywhere invalidate both physical buffers. */
    for (unsigned i = 0; i < 8; ++i) {
        bottom[sizeof(bottom) - 1 - 4*i] ^= 1;
        for (unsigned j = 0; j < 4; ++j) {
            unsigned writes = flushes;
            ctr_present_draw(top, bottom, NULL, NULL);
            assert(flushes == writes + (j < 2));
            check(frame_bottom[bottom_side ^ 1], bottom, 256, 0);
        }
    }
    /* The partial blitter only has to bring the other buffer up to date
     * after the last pixel change. The full blitter exits bypass later. */
    unsigned animated = flushes;
    for (unsigned i = 0; i < 32; ++i) {
        bottom[i * 31] ^= 1;
        ctr_present_draw(top, bottom, NULL, NULL);
        check(frame_bottom[bottom_side ^ 1], bottom, 256, 0);
    }
    assert(flushes == animated + 32);
    for (unsigned i = 0; i < 5; ++i)
        ctr_present_draw(top, bottom, NULL, NULL);
    assert(flushes == animated + (CTR_CREST_ACTIVE ? 33 : 34));

    CtrInput pad;
    keys = KEY_TOUCH | 0x90000000u | 0x801;
    slider = .55f;
    for (unsigned y = 0; y < 240; ++y) {
        for (unsigned x = 0; x < 320; ++x) {
            position = (touchPosition){x, y};
            now += FRAME_TICKS;
            assert(ctr_present_poll(&pad));
            assert(!pad.skip && pad.touch && pad.buttons == 0x891 && pad.depth == 55);
            assert(pad.touch_x == (int)((x*2+1)*2/5));
            assert(pad.touch_y == (int)((y*2+1)*2/5));
        }
    }
    now += 5 * FRAME_TICKS;
    keys = WIDE_COMBO;
    assert(ctr_present_poll(&pad) && pad.skip && pad.toggle_wide && !pad.buttons);
    assert(ctr_present_poll(&pad) && pad.skip && !pad.toggle_wide);
    assert(ctr_present_poll(&pad) && !pad.skip);
    keys = 0;
    assert(ctr_present_poll(&pad) && !pad.touch);
    keys = EXIT_COMBO | KEY_L | KEY_R;
    assert(ctr_present_poll(&pad) && pad.buttons == keys);
    keys = EXIT_COMBO;
    assert(ctr_present_poll(&pad) && !pad.buttons);
    now += 2ull * SYSCLOCK_ARM11;
    assert(!ctr_present_poll(&pad));
    keys = 0;
    assert(ctr_present_poll(&pad));
    unsigned before = flushes;
    ctr_present_draw(top, bottom, NULL, NULL);
    assert(flushes == before + 1); /* repopulate after a long pause */
    running = false;
    keys = 0;
    assert(!ctr_present_poll(&pad));

    assert(ctr_present_audio(mix, 32768) && queue_count == COUNT);
    assert(ctr_present_audio(mix, 32768) && queue_count == COUNT);
    waves[0].status = waves[1].status = NDSP_WBUF_DONE;
    assert(ctr_present_audio(mix, 32768) && queue_count == COUNT + 2);
    for (int i = 0; i < 60; ++i) assert(ctr_present_audio(mix, 32768));
    assert(!ctr_present_audio(mix, 32768) && ndsp_closed == 1);
    puts("3DS presentation, touch, input and NDSP queue tests passed.");
    return 0;
}
