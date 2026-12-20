/* From ctr/present:
 * gcc -std=c11 -Wall -Wextra -O1 -no-pie -fsanitize=address,undefined tests/auto_cadence.c -o /tmp/ctr-cadence
 * /tmp/ctr-cadence
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t u64;
#define __3DS__ 1
#define CTR_CADENCE_TEST 1
#define R_SUCCEEDED(rc) ((rc)>=0)
#define CTR_SPRINT_ACTIVE 1
#define FRAME_TICKS (560190ull * 8)
#define SYSCLOCK_ARM11 268123480ull

static struct {
    bool enabled, measure, half_rate, due;
    unsigned frame;
} diag;
enum { CAPTURE=1, PROFILE30=2, TIMINGS=4, NET=8 };
enum { OLD, NEW, FAILED };
static unsigned mode, model, queries, files;
static bool ctr_netlaunch;

static int APT_CheckNew3DS(bool *newer)
{
    ++queries;
    *newer=model==NEW; /* On failure the output alone would suggest Old. */
    return model==FAILED ? -1 : 0;
}

static bool file_switch(const char *name)
{
    assert(!ctr_netlaunch);
    ++files;
    if (!strcmp(name,"diagnostics")) return mode&CAPTURE;
    if (!strcmp(name,"fps30")) return mode&PROFILE30;
    assert(!strcmp(name,"timings"));
    return mode&TIMINGS;
}

#include "../cadence.inc"

/* Feed the scheduler one tick at a time, keeping work within budget. */
static unsigned displayed(bool battle)
{
    unsigned skipped=0, shown=0;
    u64 now=cadence.last_shown+FRAME_TICKS;
    for (unsigned i=0;i<600;++i,now+=FRAME_TICKS) {
        if (!battle && diag.half_rate)
            assert(cadence_wake(now,now,skipped)==now);
        if (cadence_skip(now,now,skipped,battle)) {
            ++skipped;
        } else {
            ++shown;
            skipped=0;
            cadence.last_shown=now;
        }
    }
    return shown;
}

static void battle_effects(void)
{
    /* Replay two periods of missed deadlines, a sustained effect and a
     * recovery. Latency never removes an input or simulation tick. */
    for (unsigned i=0;i<8;++i) {
        memset(&cadence,0,sizeof cadence);
        memset(&diag,0,sizeof diag);
        cadence.old=!!(i&1);
        diag.half_rate=!!(i&2);
        cadence_scene(true,!!(i&4));
        u64 now=20*FRAME_TICKS;
        assert(cadence_skip(now,now-FRAME_TICKS,0,true));
        assert(cadence_skip(now,now-3*FRAME_TICKS,1,true));
        assert(!cadence_skip(now,now-4*FRAME_TICKS,2,true));
        assert(!cadence.paired);
        assert(displayed(true)==600 && !cadence.pressure);
        for (unsigned j=0;j<10;++j,now+=2*FRAME_TICKS) {
            assert(cadence_skip(now,now-FRAME_TICKS,0,true));
            assert(!cadence_skip(now+FRAME_TICKS,now+FRAME_TICKS,1,true));
        }
        assert(cadence.paired==(i==7));
        if (!cadence.paired) continue;
        for (unsigned j=0;j<60;++j) {
            now+=2*FRAME_TICKS;
            assert(cadence_wake(now,now,0)==now);
            assert(cadence_skip(now,now,0,true));
            u64 deadline=now+FRAME_TICKS;
            u64 wake=cadence_wake(now,deadline,1);
            assert(wake<=deadline && wake>=deadline-FRAME_TICKS*3/8);
            assert(!cadence_skip(wake,deadline,1,true));
            now=deadline;
        }
        assert(cadence.paired && !cadence.recovered);
        diag.due=true;
        assert(!cadence_skip(now,now,0,true));
        diag.due=false;
        for (unsigned j=0;j<8;++j,now+=2*FRAME_TICKS) {
            cadence_wake(now+FRAME_TICKS,now+FRAME_TICKS,0);
            if (j==7) break;
            assert(cadence_skip(now+FRAME_TICKS,now+FRAME_TICKS,0,true));
            assert(!cadence_skip(now+2*FRAME_TICKS,now+2*FRAME_TICKS,1,true));
        }
        assert(!cadence.paired && !cadence.lead && displayed(true)==600);
        cadence.paired=true;
        cadence_scene(false,true);
        assert(!cadence.smooth && !cadence.paired && displayed(false)==300);
    }
}

int main(void)
{
    for (model=OLD;model<=FAILED;++model) for (mode=0;mode<16;++mode) {
        memset(&diag,0,sizeof diag);
        memset(&cadence,0,sizeof cadence);
        files=queries=0;
        ctr_netlaunch=mode&NET;
        cadence_init(cadence_old_3ds());
        bool paired=(mode&(PROFILE30|NET)) || (!mode && model==OLD);
        assert(diag.enabled==(!ctr_netlaunch && (mode&CAPTURE)));
        assert(diag.measure==!!(mode&(NET|CAPTURE|TIMINGS)) && diag.half_rate==paired);
        assert(queries==1 && files<=3);
        unsigned initial_files=files;
        assert(displayed(false)==(paired ? 300u : 600u));
        assert(displayed(true)==600);
        assert(displayed(false)==(paired ? 300u : 600u));
        assert(queries==1 && files==initial_files);
        assert(cadence.planned==(paired && diag.measure ? 600u : 0u));
        assert(!cadence.late && !cadence.doubles && !cadence.early);
        /* Capture deadlines still override planned and late skips. */
        diag.due=diag.enabled;
        if (diag.due) assert(!cadence_skip(9*FRAME_TICKS,FRAME_TICKS,0,false));
    }
    battle_effects();
    puts("Pacing passed 48 launch profiles, 86,400 ticks, battle pressure, captures and recovery.");
}
