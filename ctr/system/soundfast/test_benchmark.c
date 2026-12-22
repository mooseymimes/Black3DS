/* Exercise a live reference/candidate switch using the real driver state.
 * Compare every gain and divider against the DS arithmetic, including
 * negative odd samples around the floor and both sides of the word limit. */
#define CTR_BENCHMARK 1
#define CTR_RIDGE_COMPARE 1
int ctr_bench_reference;
#define main standard_mixer_tests
#include "test.c"
#undef main

int main(void)
{
    static const s16 levels[] = {-32767,-26011,-17,-1,1,13,17819,32767};
    static const unsigned pans[] = {0,1,31,63,65,97,127,127};
    const unsigned boundary = CTR_DECODE_LIMIT / 2;
    for (int i=0; i<8; ++i) {
        for (unsigned j=0; j<2048; ++j) source[i][j]=(s16)random_word();
        source[i][0]=levels[i];
        source[i][1]=i*11;
    }
    for (unsigned shift=0; shift<4; ++shift) {
        for (unsigned volume=0; volume<128; ++volume) {
            bw_sndhw_reset();
            for (int i=0; i<8; ++i) {
                bw_sndhw_setup_pcm(i, BW_SNDHW_FMT_ADPCM, source[i], sizeof source[i],
                                  1, 1, 1023, volume, shift, 510, pans[i]);
                bw_sndhw_start(i);
                Chan *c=g_hw.ch+i;
                unsigned ticks=i<3 ? boundary-1+i : i==3 ? 0 : i*25;
                c->inc=((u64)ticks << 32)/CTR_AUDIO_BLOCK;
                c->acc=~0u;
                c->out=c->dec_pcm=levels[i];
            }
            for (int j=0; j<4; ++j) {
                ctr_bench_reference=(j+1)&1;
#ifdef CTR_AUDIO_REFERENCE
                assert(!ctr_audio_native());
#else
                assert(ctr_audio_native()==!ctr_bench_reference);
#endif
                compare_adpcm(CTR_AUDIO_BLOCK,1);
            }
        }
    }
    printf("%u benchmark switches and %u frames matched all gains and dividers.\n", runs, total);
}
