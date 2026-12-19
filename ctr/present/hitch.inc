/* Included by telemetry.inc in benchmark builds only. The measured SDK
 * calls finish synchronously on the frame thread. Keep the costs between
 * actual LCD submissions, even across skipped updates or a report. */
enum { HITCH_OPEN, HITCH_READ, HITCH_OVERLAY, HITCH_PARTS, HITCH_SPANS=256 };
static struct {
    u64 since, gap, busy;
    unsigned frame, used;
    struct {
        u64 ticks[HITCH_PARTS];
        unsigned calls[HITCH_PARTS];
    } current, peak;
    /* A parent overlay timer can finish after several nested file calls.
     * Maintain the union of all completed spans in ascending end order. */
    struct { u64 begin, end; } spans[HITCH_SPANS];
} ctr_hitch;

static inline void ctr_hitch_record(int part,u64 start,u64 end)
{
    unsigned i;
    switch (part) {
    case METRIC_OPEN: i=HITCH_OPEN; break;
    case METRIC_ARCHIVE: i=HITCH_READ; break;
    case METRIC_OVERLAY: i=HITCH_OVERLAY; break;
    default: return;
    }
    if (!ctr_hitch.since) return;
    if (start<ctr_hitch.since) start=ctr_hitch.since;
    ctr_hitch.current.ticks[i]+=end-start;
    ++ctr_hitch.current.calls[i];

    unsigned n=ctr_hitch.used;
    if (n>HITCH_SPANS) return;
    while (n && ctr_hitch.spans[n-1].end>=start) {
        --n;
        if (start>ctr_hitch.spans[n].begin) start=ctr_hitch.spans[n].begin;
    }
    if (n<HITCH_SPANS) {
        ctr_hitch.spans[n].begin=start;
        ctr_hitch.spans[n].end=end;
    }
    ctr_hitch.used=n+1;
}

void ctr_hitch_submit(unsigned frame,unsigned long long previous,unsigned long long now)
{
    if (previous && now-previous>ctr_hitch.gap) {
        ctr_hitch.frame=frame;
        ctr_hitch.gap=now-previous;
        ctr_hitch.peak=ctr_hitch.current;
        ctr_hitch.busy=0;
        if (ctr_hitch.used>HITCH_SPANS) {
            /* Invalid union, distinct from the saturated one-hour timer.
             * Never silently present a partial sum as an exact duration. */
            ctr_hitch.busy=~(u64)0;
        } else {
            for (unsigned i=0;i<ctr_hitch.used;++i)
                ctr_hitch.busy+=ctr_hitch.spans[i].end-ctr_hitch.spans[i].begin;
        }
    }
    ctr_hitch.since=now;
    ctr_hitch.used=0;
    memset(&ctr_hitch.current,0,sizeof ctr_hitch.current);
}

static unsigned ctr_hitch_us(u64 ticks)
{
    return ticks>3600ull*SYSCLOCK_ARM11 ? 3600000000u :
           (unsigned)((ticks*1000000ull+SYSCLOCK_ARM11/2)/SYSCLOCK_ARM11);
}

static void ctr_hitch_report(void)
{
    char line[192];
    const u64 *ticks=ctr_hitch.peak.ticks;
    const unsigned *calls=ctr_hitch.peak.calls;
    snprintf(line,sizeof line,
        "CTR peak tick %u us %u open %u (%u) read %u (%u) overlay %u (%u) busy %u\n",
        ctr_hitch.frame,ctr_hitch_us(ctr_hitch.gap),
        ctr_hitch_us(ticks[HITCH_OPEN]),calls[HITCH_OPEN],
        ctr_hitch_us(ticks[HITCH_READ]),calls[HITCH_READ],
        ctr_hitch_us(ticks[HITCH_OVERLAY]),calls[HITCH_OVERLAY],
        ctr_hitch.busy==~(u64)0 ? ~0u : ctr_hitch_us(ctr_hitch.busy));
    ctr_report_line(line);
    /* Clear only the completed peak. Any work since the most recent LCD
     * submission belongs to the next gap, in the following window. */
    ctr_hitch.frame=0;
    ctr_hitch.gap=ctr_hitch.busy=0;
    memset(&ctr_hitch.peak,0,sizeof ctr_hitch.peak);
}
