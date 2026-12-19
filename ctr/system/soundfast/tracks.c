/* Exercise the same PXI sequencer, loading the user's own SDAT via the
 * upstream sound test's helpers. Output exists only in test.py's temp dir. */
#define main eidos_sound_tests
#include "test_snd.c"
#undef main
#include <assert.h>
#include <time.h>

int main(int argc, char **argv)
{
    static const char *tracks[] = {
        "SEQ_BGM_TITLE", "SEQ_BGM_TITLE01", "SEQ_BGM_GF_LOGO",
        "SEQ_BGM_GYM", "SEQ_SE_DECIDE2", "SEQ_BGM_T_01",
        "SEQ_BGM_VS_TRAINER", "SEQ_BGM_VS_RIVAL"
    };
    assert(argc == 2);
    bw_set_data_root(argv[1]);
    char path[1024];
    snprintf(path, sizeof path, "%s/wb_sound_data.sdat", argv[1]);
    BwSdat sd;
    assert(bw_sdat_load(&sd, path) == 0);
    FILE *samples = fopen("samples.pcm", "wb");
    assert(samples);
    for (u32 t = 0; t < sizeof tracks / sizeof tracks[0]; ++t) {
        long id = bw_sdat_find(&sd, BW_SDAT_SEQ, tracks[t]);
        assert(id >= 0);
        Loaded l;
        boot();
        bind_shared();
        assert(load_real(&sd, (u32)id, &l) == 0);
        send_real(BW_SND_CMD_START_SEQ, 0, &l);
        u32 busy = 0;
        int peak = 0;
        const unsigned seconds = t == 4 ? 2 : t == 2 ? 4 : 24;
        const u32 count = BW_AUDIO_RATE * seconds;
        s16 *pcm = malloc((size_t)count * 4);
        assert(pcm);
        clock_t start = clock();
        for (u32 n = 0; n < count; n += 256) {
            bw_snd_render(pcm + 2*n, 256);
            bw_arm7_step();
            u32 channels = popcount16(g_sw->channelStatus);
            if (channels > busy) busy = channels;
        }
        double elapsed = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        for (u32 i = 0; i < 2 * count; ++i)
            if (pcm[i] > peak) peak = pcm[i];
        printf("%-24s %2u s, %2u voices, peak %5d, %.2f ms CPU\n",
               tracks[t], seconds, busy, peak, elapsed);
        fflush(stdout);
        assert(peak > 0 && busy);
        assert(fwrite(pcm, 4, count, samples) == count);
        free(pcm);
    }
    assert(fclose(samples) == 0);
    return 0;
}
