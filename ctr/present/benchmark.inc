/* This is included only in the dedicated, fixture-checked benchmark.
 * Input ticks in qa/speed/pace-battle/input.txt are zero-based. No X,
 * save, touch, settings or diagnostic scripts are used by this route. */
static unsigned benchmark_buttons(unsigned tick)
{
    if (tick-500u<3 || tick-590u<3 || tick-1320u<5 ||
        (tick>=2570 && tick<7658 && (tick-2570)%15<3)) return 1;
    if (tick-2110u<122) return 16;
    if (tick-2260u<276) return 64;
    return 0;
}

/* Use actual LCD submissions, carrying the previous timestamp across
 * windows. Include SD and telemetry stalls in the measured tail. */
static u64 bench_last, bench_gaps[300];
static unsigned bench_n, bench_drains;
static bool bench_audio, bench_started;

static void benchmark_submit(u64 now)
{
#ifdef CTR_BENCHMARK
    extern void ctr_hitch_submit(unsigned,unsigned long long,unsigned long long);
    ctr_hitch_submit(diag.frame,bench_last,now);
#endif
    if (bench_last && bench_n<300) bench_gaps[bench_n++]=now-bench_last;
    bench_last=now;
}

static int gap_order(const void *a,const void *b)
{
    u64 x=*(const u64 *)a,y=*(const u64 *)b;
    return (x>y)-(x<y);
}

static unsigned ticks_to_gap_us(u64 gap)
{
    return gap>3600ull*SYSCLOCK_ARM11 ? 3600000000u :
           (unsigned)((gap*1000000ull+SYSCLOCK_ARM11/2)/SYSCLOCK_ARM11);
}

static unsigned gap_us(unsigned percentile)
{
    return bench_n ? ticks_to_gap_us(bench_gaps[(percentile*bench_n-1)/100]) : 0;
}

static void benchmark_report(unsigned frame)
{
    unsigned slow=0;
    /* The first interval crosses the preceding report. Record it before
     * sorting. All gaps, including that interval, remain in the results. */
    u64 other=0;
    for (unsigned i=1;i<bench_n;++i)
        if (bench_gaps[i]>other) other=bench_gaps[i];
    extern void ctr_report_gaps(unsigned,unsigned);
    ctr_report_gaps(bench_n ? ticks_to_gap_us(bench_gaps[0]) : 0,ticks_to_gap_us(other));
    for (unsigned i=0;i<bench_n;++i)
        slow+=bench_gaps[i]>SYSCLOCK_ARM11/20;
    qsort(bench_gaps,bench_n,sizeof *bench_gaps,gap_order);
    ctr_bench_report(frame,bench_n,gap_us(50),gap_us(95),gap_us(99),
                     gap_us(100),slow,bench_audio,bench_drains);
    bench_n=bench_drains=0;
}
