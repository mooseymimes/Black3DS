/* A staggered clock drives both outcomes without benchmarking a host
 * scheduler. Compare every played sample while switching decoders. */
#define CTR_TEST_STAGE_TRIAL 1
#define main standard_mixer_tests
#include "test.c"
#undef main

static unsigned ratio, stamps;

unsigned long long ctr_stamp(void)
{
    static unsigned long long ticks;
    if (stamps++ & 1) ticks += 1000u * (ctr_stage_enabled ? ratio : 100u);
    return ticks;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    ratio = atoi(argv[1]);
    bw_sndhw_reset();
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < 2048; ++j) source[i][j] = (s16)random_word();
        source[i][0] = 17;
        source[i][1] = 36;
        bw_sndhw_setup_pcm(i, BW_SNDHW_FMT_ADPCM, source[i], sizeof source[i],
                           1, 1, 1023, 16, i & 3, 500 + 8 * i, 8 * i);
        bw_sndhw_start(i);
    }
    for (unsigned j = 0; j < CTR_TRIALS + 4; ++j) {
        compare(1, 1);
        compare(171, 1);
        if (j + 1 >= CTR_TRIALS) assert(ctr_stage_enabled == (ratio && ratio < 95));
    }
    assert(stamps == 2 * CTR_TRIALS);
    printf("Decoder clock ratio %u%%, staged %d, %u calls matched.\n", ratio, ctr_stage_enabled, runs);
    return 0;
}
