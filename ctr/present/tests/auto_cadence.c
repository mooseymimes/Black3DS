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

/* Run the poll loop's clock over a menu with a fixed cost per update and
 * per drawn picture. Return the pictures shown in ten seconds. */
static unsigned menu_run(u64 update,u64 draw,bool full,u64 *behind)
{
    memset(&cadence,0,sizeof cadence);
    memset(&diag,0,sizeof diag);
    diag.half_rate=cadence.old=true;
    cadence_scene(full,true);
    u64 now=100*FRAME_TICKS,deadline=now;
    unsigned skipped=0,shown=0;
    *behind=0;
    for (unsigned i=0;i<600;++i) {
        u64 wake=deadline;
        if (!cadence.full || cadence.paired) wake=cadence_wake(now,deadline,skipped);
        if (now<wake) now=wake;
        if (cadence_skip(now,deadline,skipped,full)) ++skipped;
        else {
            ++shown;
            skipped=0;
            now+=draw;
            cadence.last_shown=now;
        }
        now+=update;
        deadline+=FRAME_TICKS;
        if (i>60 && now>deadline && now-deadline>*behind) *behind=now-deadline;
    }
    return shown;
}

static void menu_pacing(void)
{
    const u64 ms=SYSCLOCK_ARM11/1000;
    u64 behind;
    /* Light pictures double the rate. Heavy ones settle at the old pace.
     * The game itself never falls behind in either case. */
    assert(menu_run(2*ms,8*ms,false,&behind)==300);
    assert(menu_run(2*ms,8*ms,true,&behind)==600 && !behind);
    assert(menu_run(2*ms,14*ms,true,&behind)==600 && !behind);
    for (unsigned draw=15;draw<=27;++draw) {
        unsigned n=menu_run(2*ms,draw*ms,true,&behind);
        assert(n>=300 && behind<=2*FRAME_TICKS);
        printf("%s%u",draw==15 ? "Menu pictures in ten seconds at 15 to 27 ms each: " : " ",n);
    }
    puts("");
}

static void field_recovery(void)
{
    /* 4 ms of logic followed by a 27 ms visible tick. Both fit one
     * display period together. No simulation step may escape the clock. */
    memset(&diag,0,sizeof diag);
    memset(&cadence,0,sizeof cadence);
    diag.half_rate=cadence.old=true;
    cadence_scene(false,false);
    u64 t=FRAME_TICKS,deadline=100*t,now=deadline;
    for (unsigned i=0;i<120;++i) {
        u64 wake=cadence_wake(now,deadline,0);
        assert(wake==deadline);
        if (now<wake) now=wake;
        if (i>8) assert(now==deadline);
        assert(cadence_skip(now,deadline,0,false));
        now+=t/4; deadline+=t;
        wake=cadence_wake(now,deadline,1);
        assert(wake>=deadline-t*3/4 && wake<=deadline);
        if (now<wake) now=wake;
        assert(!cadence_skip(now,deadline,1,false));
        now+=13*t/8; deadline+=t;
        if (i>8) assert(now==deadline);
    }
    cadence_scene(false,false);
    assert(!cadence.lead && !cadence.heavy);
    cadence.draw_start=100*t;
    cadence_wake(107*t,108*t,0);
    assert(cadence.lead<=3*t/8 && !cadence.heavy);
    puts("Old 3DS repeated heavy field draws met paired deadlines and isolated stalls did not open the budget.");
}

static void stereo_boundaries(void)
{
    const u64 t=FRAME_TICKS, end=100*t;
    enum { OLD_MODEL=1,PAIRED=2,DIAGNOSTICS=4,STEREO=8,BATTLE=16,DOUBLE_SKIP=32 };
    /* Exercise the real LCD submission signal, independent of the depth
     * slider. Neither a mono view nor a capture run inherits this budget. */
    for (unsigned mask=0;mask<64;++mask) {
        memset(&diag,0,sizeof diag);
        memset(&cadence,0,sizeof cadence);
        cadence.old=mask&OLD_MODEL;
        diag.half_rate=mask&PAIRED;
        diag.enabled=mask&DIAGNOSTICS;
        bool stereo=mask&STEREO,battle=mask&BATTLE;
        cadence_scene(battle,false);
        assert(!cadence_skip(end-2*t,end-2*t,(mask&DOUBLE_SKIP) ? 2 : 1,battle));
        cadence.last_shown=end;
        cadence_submit(stereo);
        const bool active=mask==(OLD_MODEL|PAIRED|STEREO|DOUBLE_SKIP);
        assert(cadence.stereo_recovery==active);
        assert(cadence_skip(end+t,end-t,1,battle)==!active);
        assert(!cadence.stereo_recovery);
    }
    cadence.old=diag.half_rate=true;
    diag.enabled=false;
    cadence_scene(false,false);
    assert(!cadence_skip(end-2*t,end-2*t,2,false));
    cadence.last_shown=end;
    cadence_submit(true);
    assert(cadence_skip(end+t,end-3*t/2,1,false));
    assert(!cadence_skip(end+t,end-3*t,2,false));
    cadence_submit(true);
    cadence_scene(true,true);
    assert(!cadence.stereo_recovery);
}

typedef struct { unsigned shown, doubles, adjacent; u64 elapsed; } Sample;

/* Alternate a map update and an ordinary tick. Charge the same draw
 * cost to both runs so only the scheduling decision changes. */
static Sample stereo_field(bool stereo,unsigned phase,unsigned heavy)
{
    const u64 t=FRAME_TICKS, start=100*t, ms=SYSCLOCK_ARM11/1000;
    u64 now=start,deadline=start;
    bool doubled=false;
    unsigned skipped=0;
    Sample result={0};
    memset(&diag,0,sizeof diag);
    memset(&cadence,0,sizeof cadence);
    cadence.old=diag.half_rate=diag.measure=true;
    for (unsigned i=0;i<600;++i) {
        const u64 wake=cadence_wake(now,deadline,skipped);
        if (now<wake) now=wake;
        const bool skip=cadence_skip(now,deadline,skipped,false);
        assert(!skip || skipped<2);
        if (skip && skipped && now>deadline+3*t) deadline=now-3*t;
        deadline+=t;
        now+=((i+phase)&1 ? 9 : heavy)*ms;
        if (skip) {
            ++skipped;
            continue;
        }
        now+=7*ms;
        result.adjacent+=doubled && skipped==2;
        doubled=skipped==2;
        skipped=0;
        ++result.shown;
        cadence.last_shown=now;
        cadence_submit(stereo);
    }
    result.doubles=cadence.doubles;
    result.elapsed=now-start;
    return result;
}

static void stereo_recovery(void)
{
    unsigned previous=0,current=0,shown=0,baseline=0;
    for (unsigned phase=0;phase<2;++phase) {
        for (unsigned cost=18;cost<=19;++cost) {
            Sample a=stereo_field(false,phase,cost), b=stereo_field(true,phase,cost);
            assert(b.doubles && b.shown>=a.shown);
            assert(b.elapsed>=600*FRAME_TICKS && b.elapsed<=604*FRAME_TICKS);
            assert(b.adjacent<a.adjacent);
            previous+=a.adjacent;
            current+=b.adjacent;
            baseline+=a.shown;
            shown+=b.shown;
        }
        Sample easy=stereo_field(true,phase,16), hard=stereo_field(true,phase,29);
        assert(easy.shown==300 && !easy.doubles);
        assert(hard.shown>=200 && hard.doubles>190);
    }
    printf("Stereo recovery, 2400 ticks, consecutive three-tick gaps %u -> %u, displays %u -> %u.\n",
           previous,current,baseline,shown);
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
    menu_pacing();
    field_recovery();
    stereo_boundaries();
    stereo_recovery();
    puts("Pacing passed 48 launch profiles, 86,400 ticks, battle pressure, captures and recovery.");
}
