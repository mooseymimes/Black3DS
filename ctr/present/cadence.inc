/* A cheap field tick and an expensive visible tick share one budget.
 * Always anchor the start of the pair to the absolute clock. Let the
 * visible tick use slack from the first tick only when previous draws
 * needed it. Never move the following pair or accumulate time credit. */
static struct {
    u64 draw_start, lead, last_shown;
    unsigned planned, late, doubles, early;
} cadence;

static u64 cadence_wake(u64 before,u64 deadline,unsigned skipped)
{
    if (!skipped && cadence.draw_start) {
        const u64 end=cadence.draw_start+FRAME_TICKS;
        const u64 extra=before>end ? before-end : 0;
        const u64 decay=FRAME_TICKS/32;
        cadence.lead=cadence.lead>decay ? cadence.lead-decay : 0;
        if (extra>cadence.lead)
            cadence.lead=extra>FRAME_TICKS*3/8 ? FRAME_TICKS*3/8 : extra;
    }
    return skipped==1 ? deadline-cadence.lead : deadline;
}

static bool cadence_skip(u64 now,u64 deadline,unsigned skipped,bool battle)
{
    const bool pair=diag.half_rate && !battle;
    const bool planned=pair && !skipped;
    /* Spread catch-up skips apart. Two in a row change field parity
     * and cost at least three updates between LCD submissions. Retain
     * that escape valve for sustained overload. In battle, react to a
     * growing backlog before it reaches a full missed refresh. */
    /* Give the LCD priority when a long tick has already consumed two
     * display periods. Keep the second skip for severe overload. */
    const bool overdue=CTR_SPRINT_ACTIVE && skipped && cadence.last_shown &&
        now>=cadence.last_shown+2*FRAME_TICKS;
    const u64 limit=skipped ? (overdue ? 3 : 2)*FRAME_TICKS :
                    battle ? 3*FRAME_TICKS/4 : FRAME_TICKS;
    const bool skip=!diag.due && skipped<2 && (planned || now>=deadline+limit);
    if (!pair) cadence.lead=0;
    cadence.draw_start=pair && !skip ? now : 0;
    if (diag.measure) {
        if (skip) {
            if (planned) ++cadence.planned;
            else ++cadence.late;
            if (skipped) ++cadence.doubles;
        }
        if (pair && skipped==1 && now<deadline) ++cadence.early;
    }
    return skip;
}

void ctr_cadence_stats(unsigned *planned,unsigned *late,unsigned *doubles,unsigned *early)
{
    *planned=cadence.planned;
    *late=cadence.late;
    *doubles=cadence.doubles;
    *early=cadence.early;
    cadence.planned=cadence.late=cadence.doubles=cadence.early=0;
}

#ifndef CTR_BENCHMARK
/* Playable builds share the timestamp taken after both GSP swaps. Report
 * only the count and maximum, without keeping or sorting a gap array.
 * The last submission survives a report so its own cost is observable. */
static struct {
    u64 previous, peak;
    unsigned count, slow, frame;
} stridepan;

static inline void stridepan_submit(u64 now)
{
    if (stridepan.previous) {
        const u64 gap=now-stridepan.previous;
        ++stridepan.count;
        if (gap>SYSCLOCK_ARM11/20) ++stridepan.slow;
        if (gap>stridepan.peak) {
            stridepan.peak=gap;
            stridepan.frame=diag.frame;
        }
    }
    stridepan.previous=now;
}

void ctr_stridepan_gaps(unsigned *count,unsigned *over50,unsigned *peak_us,unsigned *peak_frame)
{
    *count=stridepan.count;
    *over50=stridepan.slow;
    *peak_us=stridepan.peak>3600ull*SYSCLOCK_ARM11 ? 3600000000u :
        (unsigned)((stridepan.peak*1000000ull+SYSCLOCK_ARM11/2)/SYSCLOCK_ARM11);
    *peak_frame=stridepan.frame;
    stridepan.peak=0;
    stridepan.count=stridepan.slow=stridepan.frame=0;
}
#endif
