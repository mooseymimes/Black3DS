/* Compare paired and original stereo loops at every sequencer split,
 * including the odd-frame cleanup and the exact word buffer boundary. */
#define CTR_BENCHMARK 1
int ctr_bench_reference;
#define main standard_mixer_tests
#include "test.c"
#undef main

/* The second transition ignores only the first sign. Clamp before
 * applying the second step, even on a same-byte sign reversal. */
static void transitions(void)
{
    static const s32 levels[]={-32767,-32766,-1,0,1,32766,32767};
    unsigned cases=0;
    for (unsigned row=0;row<89;++row)
    for (unsigned byte=0;byte<256;++byte)
    for (unsigned i=0;i<sizeof levels/sizeof levels[0];++i) {
        CtrAdpcm ref={NULL,0,row<<4,levels[i]},test=ref;
        ctr_adpcm_nibble(&ref,byte&15);
        assert(ctr_adpcm_pair(&test,byte)==ref.pcm);
        ctr_adpcm_nibble(&ref,byte>>4);
        assert(test.pcm==ref.pcm && test.row==ref.row);
        ++cases;
    }
    printf("%u two-sample ADPCM transitions matched.\n",cases);
}

/* Compare the gain specializations before clipping or master volume
 * could hide a difference. Check fractional carry and untouched tails. */
static void gain_cases(void)
{
    static const int pans[]={0,1,63,64,65,127,128};
    static const u64 steps[]={0,1,1ull<<31,1ull<<32,7ull<<30,(2ull<<32)-1};
    s32 pcm[CTR_WORD_LIMIT+1];
    CtrStereo32 old[CTR_AUDIO_BLOCK], now[CTR_AUDIO_BLOCK];
    unsigned cases=0;
    for (unsigned i=0; i<=CTR_WORD_LIMIT; ++i)
        pcm[i]=(i%4==0) ? -32767 : (i%4==1) ? 32767 : (s16)random_word();
    for (int volume=0; volume<=128; ++volume)
    for (int shift=0; shift<4; ++shift)
    for (unsigned p=0; p<sizeof pans/sizeof *pans; ++p)
    for (unsigned k=0; k<sizeof steps/sizeof *steps; ++k) {
        u32 n=1+cases%CTR_AUDIO_BLOCK;
        Chan a={.volume=volume,.shift=shift,.acc=random_word(),.inc=steps[k]}, b;
        memcpy(&b,&a,sizeof a);
        for (int j=0; j<CTR_AUDIO_BLOCK; ++j) {
            old[j].l=(s32)(random_word() & 0x7ffffff)-0x4000000;
            old[j].r=(s32)(random_word() & 0x7ffffff)-0x4000000;
        }
        memcpy(now,old,sizeof old);
        ctr_render_words(&a,old,n,pans[p],pcm);
        ctr_sprint_words(&b,now,n,pans[p],pcm);
        assert(!memcmp(old,now,sizeof old));
        assert(!memcmp(&a,&b,sizeof a));
        ++cases;
    }
    printf("%u Sprint pre-clip gain and pan cases matched.\n",cases);
}

/* For the decoder's direct-to-mix path, verify both accumulator modes
 * before clipping. Real instrument timers can land either side of unity
 * and still step exactly once per frame. A carry just across that limit
 * must keep the staged resampler. Check both nibble alignments too. */
static void unit_cases(void)
{
    CtrStereo32 old[CTR_AUDIO_BLOCK], now[CTR_AUDIO_BLOCK];
    s32 samples[CTR_WORD_LIMIT+1];
    const u64 tick=1ull<<32;
    unsigned cases=0;
    for (u32 n=1; n<=CTR_AUDIO_BLOCK; ++n)
    for (unsigned odd=0; odd<2; ++odd)
    for (unsigned rate=0; rate<5; ++rate)
    for (unsigned first=0; first<2; ++first) {
        const u64 steps[]={tick,tick-1,tick+1,tick-1,tick+1};
        const u32 phases[]={random_word(),n,~0u-n,n-1,~0u-n+1};
        u8 *data=(u8 *)source[0];
        for (unsigned j=0;j<4+(n+odd+4)/2;j++)
            data[j]=n%3 ? (u8)random_word() : (j&1 ? 0x77 : 0xff);
        const int volume=(cases+odd+n)%128, pan=(n+43*cases)%128;
        Chan c={.volume=volume,.shift=(cases/128)%4,.pan=pan,.src=data,
                .inc=steps[rate],.acc=phases[rate],.pos=1+odd,.dec_pos=2+odd,
                .dec_index=n%3 ? random_word()%89 : 88,
                .dec_pcm=odd ? -32767 : 32767};
        Chan ref;
        memcpy(&ref,&c,sizeof c);
        for (int j=0;j<CTR_AUDIO_BLOCK;++j)
            old[j]=(CtrStereo32){(s16)random_word(),(s16)random_word()};
        memcpy(now,old,sizeof old);
        if (first) memset(old,0,n*sizeof(*old));
        const u32 ticks=(u32)((c.acc+n*c.inc)>>32);
        assert((ticks==n)==(rate<3));
        ctr_stage_words(&ref,samples,ticks);
        ctr_render_words(&ref,old,n,pan,samples);
        if (first) ctr_tempo_seed(&c,now,n,pan,ticks);
        else ctr_resample_words(&c,now,n,pan,ticks,7);
        assert(!memcmp(&ref,&c,sizeof c));
        assert(!memcmp(old,now,sizeof old));
        ++cases;
    }
    printf("%u direct mixer, timing boundary and seed cases matched.\n",cases);
}

/* Exercise multiple grouped voices at different rates, alongside
 * a panned voice in either lane. Poison both accumulators to catch a
 * leaked partial sum or an untouched right channel. Compare every word
 * before master clipping, the trailing guard and each decoder state. */
static void group_cases(void)
{
    CtrStereo32 expected_mix[CTR_AUDIO_BLOCK+1], actual[CTR_AUDIO_BLOCK+1];
    const u64 tick=1ull<<32;
    unsigned cases=0;
    for (unsigned k=0; k<16; ++k) {
        for (unsigned j=0; j<2048; ++j) source[k][j]=(s16)random_word();
        source[k][0]=(k&1) ? 32767 : -32767;
        source[k][1]=88;
    }
    for (unsigned n=1; n<=CTR_AUDIO_BLOCK; ++n)
    for (unsigned count=1; count<=15; ++count)
    for (unsigned override=0; override<=1; ++override) {
        bw_sndhw_reset();
        const u32 lane=n&1;
        const u32 group=(1u<<count)-1;
        const u32 mask=group|(1u<<15);
        bw_sndhw_set_master_pan(override ? (int)((n*3+count)&127) : -1);
        for (unsigned i=0; i<16; ++i) {
            unsigned pan=i==15 || override ? 19 : (n+count)&127;
            bw_sndhw_setup_pcm(i,BW_SNDHW_FMT_ADPCM,source[i],sizeof source[i],
                               1,1,1023,1+(n+9*i)%30,(n+i)&3,512,pan);
            bw_sndhw_start(i);
            Chan *c=&g_hw.ch[i];
            if ((i+n)&1) chan_tick(c,1);
            c->acc=random_word();
            c->inc=(i%4==0) ? 0 : (i%4==1) ? tick/3 :
                   (i%4==2) ? 2*tick-1 : tick+tick/2;
        }
        __typeof__(g_hw) initial=g_hw;
        CtrVoices job={.n=n,.native=15};
        job.mask[lane]=mask;
        job.narrow[lane]=expected_mix;
        memset(expected_mix,0x6e,sizeof expected_mix);
        memcpy(actual,expected_mix,sizeof actual);
        ctr_voice_lane(&job,lane);
        __typeof__(g_hw) final=g_hw;
        g_hw=initial;
        job.group=override ? 0xffff : 0x7fff; /* includes the other lane */
        job.narrow[lane]=actual;
        ctr_voice_lane(&job,lane);
        assert(!memcmp(&final,&g_hw,sizeof final));
        assert(!memcmp(actual,expected_mix,sizeof actual));
        g_hw=initial;
        compare_adpcm(n,1);
        ++cases;
    }
    printf("%u shared pan groups matched separate pans and reference output.\n",cases);
}

static void output_cases(void)
{
    /* Compare full-scale extrema, negative rounding and both sides of
     * every saturation threshold at every legal master volume. */
    unsigned checks=0;
    for (int master=0; master<=127; ++master) {
        const s64 edge=master ? (1LL<<36)/master : 0;
        for (int i=0; i<130; ++i) {
            s32 value=i==0 ? INT32_MIN : i==1 ? INT32_MAX : (s32)random_word();
            if (master && i>=2 && i<=11 && edge+2<=INT32_MAX)
                value=(s32)((i%2 ? -edge : edge)+i/2-3);
            assert(ctr_narrow_pcm16(value,master<<11)==ctr_pcm16(value,master));
            ++checks;
        }
    }
    printf("%u narrow master gain and clipping cases matched.\n",checks);
}

int main(void)
{
    output_cases();
    static const u32 pans[8] = {0, 1, 20, 63, 64, 65, 126, 127};
    for (int i=0; i<8; ++i) {
        for (int j=0; j<2048; ++j) source[i][j] = (s16)random_word();
        source[i][0] = i&1 ? 32767 : -32767;
        source[i][1] = 88;
    }
    unsigned total_paired = 0;
    for (u32 n=1; n<=CTR_AUDIO_BLOCK; ++n) {
        for (unsigned shift=0; shift<4; ++shift) {
            bw_sndhw_reset();
            for (int i=0; i<8; ++i) {
                bw_sndhw_setup_pcm(i, BW_SNDHW_FMT_ADPCM, source[i], sizeof source[i],
                                   1, 1, 1023, (n+11*i)&63, shift, 512, pans[i]);
                bw_sndhw_start(i);
                Chan *c = g_hw.ch+i;
                const u32 ticks[] = {0, 1, n-1, n, n+1, CTR_WORD_LIMIT-1,
                                     CTR_WORD_LIMIT, CTR_WORD_LIMIT+1};
                c->inc = ((u64)ticks[i] << 32)/n;
                c->acc = ~0u;
            }
            __typeof__(g_hw) original = g_hw;
            for (int mode=0; mode<2; ++mode) {
                g_hw = original;
                ctr_bench_reference = mode;
                compare(n, 1);
                unsigned paired, eligible;
                ctr_audio_pair_stats(&paired, &eligible);
                assert(eligible == 8*n);
                assert(paired == (mode ? 0 : 7*n));
                total_paired += paired;
                ctr_audio_pair_stats(&paired, &eligible);
                assert(!eligible && !paired);
            }
        }
    }
    printf("%u paired and Relay comparisons matched, %u paired voice frames.\n",
           runs, total_paired);
    transitions();
    gain_cases();
    unit_cases();
    group_cases();
}
