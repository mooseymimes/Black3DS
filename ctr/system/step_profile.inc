/* Included by telemetry.inc after elapsed_ms(). OSThreads run cooperatively.
 * Pause when Eidos enters the host frame, even for a game call spanning an
 * IRQ wait. The saved outer scope is then still valid when the game wakes. */
#include "step_profile.h"

static struct {
    u64 spent[CTR_STEP_COUNT], since, prepare, poll;
    unsigned lists, bytes, turns;
    int active;
} ctr_steps;

static void ctr_step_charge(u64 now)
{
    u64 elapsed = now - ctr_steps.since;
    /* A deferred swap can be resolved inside any one of these scopes. */
    u64 prepare = ticks[METRIC_PREPARE] - ctr_steps.prepare;
    if (elapsed > prepare)
        ctr_steps.spent[ctr_steps.active] += elapsed - prepare;
    ctr_steps.since = now;
    ctr_steps.prepare = ticks[METRIC_PREPARE];
}

int ctr_step_switch(int next, unsigned bytes)
{
    int previous = ctr_steps.active;
    if (ctr_steps.since) {
        ctr_step_charge(svcGetSystemTick());
        if (bytes) {
            ++ctr_steps.lists;
            ctr_steps.bytes += bytes;
        }
    }
    ctr_steps.active = next;
    return previous;
}

void ctr_step_resume(void)
{
    ctr_steps.prepare = ticks[METRIC_PREPARE];
    ctr_steps.since = svcGetSystemTick();
}

void ctr_step_halt(void)
{
    if (ctr_steps.since) {
        ctr_step_charge(svcGetSystemTick());
        ctr_steps.since = 0;
        ++ctr_steps.turns;
    }
}

void ctr_step_poll(unsigned long long start)
{
    ctr_steps.poll += svcGetSystemTick() - start;
}

static void ctr_step_report(void)
{
    char line[320];
    u64 total = 0;
    unsigned ms[CTR_STEP_COUNT];
    for (int i = 0; i < CTR_STEP_COUNT; ++i) {
        total += ctr_steps.spent[i];
        ms[i] = (unsigned)(ctr_steps.spent[i] * 1000 / SYSCLOCK_ARM11);
    }
    /* Retain the original combined field and systems counters for older reports.
     * These subscopes exclude graphics lists, which have their own timer. */
    u64 field=ctr_steps.spent[CTR_STEP_FIELD];
    for (int i=CTR_STEP_CONTROL;i<CTR_STEP_PROCESS;++i) field+=ctr_steps.spent[i];
    u64 systems=ctr_steps.spent[CTR_STEP_SYSTEMS];
    for (int i=CTR_STEP_PROCESS;i<CTR_STEP_COUNT;++i) systems+=ctr_steps.spent[i];
    snprintf(line, sizeof line,
        "CTR game ms %u (%u ticks), exclusive IRQ %u, VRAM %u, tasks %u, BG/DMA %u, systems %u, "
        "field %u, blocks %u, map %u, actors %u, FX %u, FIFO %u (%u lists, %u KiB), "
        "other %u, separate poll+pace %u\n",
        (unsigned)(total * 1000 / SYSCLOCK_ARM11), ctr_steps.turns,
        ms[CTR_STEP_IRQ], ms[CTR_STEP_VRAM], ms[CTR_STEP_TASKS], ms[CTR_STEP_BG],
        (unsigned)(systems*1000/SYSCLOCK_ARM11), (unsigned)(field*1000/SYSCLOCK_ARM11),
        ms[CTR_STEP_BLOCKS], ms[CTR_STEP_MAP],
        ms[CTR_STEP_ACTORS], ms[CTR_STEP_FX], ms[CTR_STEP_FIFO], ctr_steps.lists,
        ctr_steps.bytes / 1024, ms[CTR_STEP_OS], (unsigned)(ctr_steps.poll * 1000 / SYSCLOCK_ARM11));
    ctr_report_line(line);
    if (field) {
        snprintf(line,sizeof line,
            "CTR field ms control %u, subscreen %u, motion %u, tasks %u, map update %u, other %u\n",
            ms[CTR_STEP_CONTROL],ms[CTR_STEP_SUBSCREEN],ms[CTR_STEP_MOTION],
            ms[CTR_STEP_FIELD_TASKS],ms[CTR_STEP_MAP_UPDATE],ms[CTR_STEP_FIELD]);
        ctr_report_line(line);
    }
    if (ms[CTR_STEP_PROCESS] || ms[CTR_STEP_CELLS]) {
        snprintf(line,sizeof line,
            "CTR systems ms process %u, sound control %u, script %u, animation %u, "
            "stage %u, cells %u, particles %u, other %u\n",
            ms[CTR_STEP_PROCESS],ms[CTR_STEP_SOUND],ms[CTR_STEP_SCRIPT],ms[CTR_STEP_ANIM],
            ms[CTR_STEP_STAGE],ms[CTR_STEP_CELLS],ms[CTR_STEP_PARTICLES],ms[CTR_STEP_SYSTEMS]);
        ctr_report_line(line);
    }
    /* Reporting runs during a host poll, with any game scope paused. */
    memset(ctr_steps.spent, 0, sizeof ctr_steps.spent);
    ctr_steps.poll = ctr_steps.lists = ctr_steps.bytes = ctr_steps.turns = 0;
}
