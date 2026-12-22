/* Deterministic Old 3DS handoffs, including a worker suspended beyond
 * the driver's lock and a bank change before that worker resumes. */
#define main standard_mixer_tests
#include "test.c"
#undef main

enum { EARLY, LATE, CANCEL };
static int mode, gain;
static unsigned offers, stamps;
static void (*pending)(void);

unsigned long long ctr_stamp(void)
{
    static unsigned long long ticks;
    unsigned trial=stamps/2;
    if (stamps++ & 1) ticks += gain && ((trial+1)&2) ? 600 : 1000;
    return ticks;
}

int ctr_audio_shared_ready(void) { return !pending; }

void ctr_audio_offer(void (*fn)(void))
{
    ++offers;
    pending=fn;
    if (mode==EARLY) fn();
}

int ctr_audio_collect(void)
{
    assert(pending);
    if (mode!=LATE) pending=NULL;
    return mode==EARLY;
}

static void resume(void)
{
    assert(pending);
    /* Run the delayed job twice, with and without live data. It must
     * depend only on its snapshot, and never write a live voice. */
    __typeof__(ctr_snapshot) initial=ctr_snapshot;
    pending();
    __typeof__(ctr_snapshot) expected_job=ctr_snapshot;
    CtrStereo32 stereo[CTR_AUDIO_BLOCK];
    memcpy(stereo,ctr_snapshot.mix,ctr_snapshot.n*sizeof(*stereo));
    ctr_snapshot=initial;
    memset(source,0,sizeof source);
    bw_sndhw_reset();
    __typeof__(g_hw) reset=g_hw;
    pending();
    assert(!memcmp(&reset,&g_hw,sizeof reset));
    assert(!memcmp(&expected_job,&ctr_snapshot,sizeof expected_job));
    assert(!memcmp(stereo,ctr_snapshot.mix,ctr_snapshot.n*sizeof(*stereo)));
    pending=NULL;
}

int main(int argc,char **argv)
{
    (void)argv;
    gain=argc>1;
    for (unsigned trial=0; trial<48; ++trial) {
        bw_sndhw_reset();
        for (int i=0; i<16; ++i) {
            for (int j=0;j<2048;++j) source[i][j]=(s16)random_word();
            source[i][0]=1234;
            source[i][1]=17;
            bw_sndhw_setup_pcm(i,BW_SNDHW_FMT_ADPCM,source[i],sizeof source[i],
                               1,1,1023,10+i,i&3,530+i*79,i*7);
            bw_sndhw_start(i);
            if (i==0) g_hw.ch[i].inc=2ull<<32; /* not eligible */
            if (i==1) g_hw.ch[i].inc=(2ull<<32)-1;
            g_hw.ch[i].acc=0xffffffffu;
        }
        bw_sndhw_set_master_pan(trial&1 ? 75 : -1);
        if (trial&2) compare(1,1); /* both nibble alignments */
        mode=trial==5 ? LATE : trial==9 || (trial>=38 && trial<42) ? CANCEL : EARLY;
        unsigned previous=offers;
        compare(CTR_AUDIO_BLOCK,1);
        if (mode==LATE) {
            assert(pending);
            compare(CTR_AUDIO_BLOCK,1);
            resume();
        }
        if (trial<32 && mode!=EARLY) assert(offers==previous+1);
        if (trial>=32) assert(offers==previous+(gain && trial<42));
    }
    assert(offers==(gain ? 26u : 16u) && stamps==64);
    printf("Matched %u mixer calls. Sharing disabled after %s.\n",runs,
           gain ? "four consecutive misses" : "flat timing");
}
