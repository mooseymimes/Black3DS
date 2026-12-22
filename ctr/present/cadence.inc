static bool cadence_old_3ds(void)
{
#if defined(__3DS__) && (defined(__arm__) || defined(CTR_CADENCE_TEST))
    bool newer = true;
    return R_SUCCEEDED(APT_CheckNew3DS(&newer)) && !newer;
#else
    return false;
#endif
}

#ifndef CTR_BENCHMARK
/* On a normal Old 3DS launch, budget two updates per field display
 * without enabling profiling. Keep the explicit capture and timing
 * modes reproducible on both models, including full-rate controls. */
static void cadence_init(bool old)
{
    diag.enabled = !ctr_netlaunch && file_switch("diagnostics");
    const bool paired = ctr_netlaunch || file_switch("fps30");
    diag.measure = diag.enabled || ctr_netlaunch || file_switch("timings");
    diag.half_rate = paired || (old && !diag.measure);
}
#endif

/* A cheap field tick and an expensive visible tick share one budget.
 * Always anchor the start of the pair to the absolute clock. Let the
 * visible tick use slack from the first tick only when previous draws
 * needed it. Never move the following pair or accumulate time credit. */
static struct {
    u64 draw_start, lead, last_shown;
    unsigned planned, late, doubles, early;
    bool old, full, smooth, paired, double_skip, stereo_recovery;
    unsigned pressure, recovered, heavy;
} cadence;

/* Battles and the GPU menus are full rate: every update is shown while
 * it can keep up. */
static void cadence_scene(bool full,bool smooth)
{
    cadence.full=full;
    cadence.lead=cadence.draw_start=0;
    cadence.smooth=full && smooth && cadence.old && diag.half_rate;
    cadence.paired=false;
    cadence.double_skip=cadence.stereo_recovery=false;
    cadence.pressure=cadence.recovered=cadence.heavy=0;
}

/* Use the eyes actually sent to the LCD. A flat UI can leave the
 * physical depth slider at 100% for the entire scene. */
static inline void cadence_submit(bool stereo)
{
    cadence.stereo_recovery=CTR_SPRINT_ACTIVE && stereo && cadence.double_skip;
}

static u64 cadence_wake(u64 before,u64 deadline,unsigned skipped)
{
    if (!skipped && cadence.draw_start) {
        const u64 end=cadence.draw_start+FRAME_TICKS;
        const u64 extra=before>end ? before-end : 0;
        /* Only measure a complete rendered tick before sleeping. A
         * short tick that skipped the LCD cannot prove headroom. */
        if (cadence.paired) {
            if (extra<=FRAME_TICKS/8) ++cadence.recovered;
            else if (cadence.recovered) --cadence.recovered;
            if (cadence.recovered>=8) {
                cadence_scene(true,true);
                return deadline;
            }
        }
        const u64 decay=FRAME_TICKS/32;
        cadence.lead=cadence.lead>decay ? cadence.lead-decay : 0;
        u64 cap=FRAME_TICKS*3/8;
        /* Some field views need more than 23 ms, even with a very
         * short logic-only tick. Reclaim slack only after three such
         * draws, never for an isolated load, battle or scripted run.
         * Keep the next pair on its original absolute deadline. */
        if (cadence.old && !cadence.paired && !diag.enabled && CTR_SPRINT_ACTIVE) {
            if (extra>cap && extra<FRAME_TICKS) {
                if (cadence.heavy<4) ++cadence.heavy;
            } else if (cadence.heavy) --cadence.heavy;
            if (cadence.heavy>=3) cap=FRAME_TICKS*3/4;
        }
        if (extra>cadence.lead) cadence.lead=extra>cap ? cap : extra;
    }
    return skipped==1 ? deadline-cadence.lead : deadline;
}

static bool cadence_skip(u64 now,u64 deadline,unsigned skipped,bool full)
{
    const bool pair=diag.half_rate && (!full || cadence.paired);
    const bool planned=pair && !skipped;
    /* Spread catch-up skips apart. Two in a row change field parity
     * and cost at least three updates between LCD submissions. Retain
     * that escape valve for sustained overload. In battle, react to a
     * growing backlog before it reaches a full missed refresh. */
    /* Give the LCD priority when a long tick has already consumed two
     * display periods. Keep the second skip for severe overload. */
    const bool overdue=CTR_SPRINT_ACTIVE && skipped && cadence.last_shown &&
        now>=cadence.last_shown+2*FRAME_TICKS;
    u64 limit=skipped ? (overdue ? 3 : 2)*FRAME_TICKS :
              full ? 3*FRAME_TICKS/4 : FRAME_TICKS;
    /* A second skip flips which half of the field pair draws the next
     * scene. The expensive GX tick can now precede the skip decision
     * instead of following it. Give the next pair half a tick of
     * hysteresis to avoid two three-tick gaps in a row just because the
     * work changed sides. Keep the original absolute deadlines, the
     * overdue LCD rule, and catch-up for sustained overload. */
    const bool field=CTR_SPRINT_ACTIVE && cadence.old && pair && !full && !diag.enabled;
    if (field && skipped==1 && !overdue && cadence.stereo_recovery)
        limit+=FRAME_TICKS/2;
    const bool skip=!diag.due && skipped<2 && (planned || now>=deadline+limit);
    if (!skip) {
        cadence.double_skip=field && skipped==2;
        cadence.stereo_recovery=false;
    }
    /* A single SD hiccup can cost two consecutive displays. Wait for
     * sustained misses before giving two battle updates one LCD budget.
     * Never count planned skips or force a diagnostic capture to wait. */
    if (full && cadence.smooth && !pair && !diag.due) {
        if (skip) cadence.pressure+=2;
        else if (cadence.pressure) --cadence.pressure;
        if (cadence.pressure>=8) cadence.paired=true;
    }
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
