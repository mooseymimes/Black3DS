#pragma once

/* This header is also included from game units with their own DS types. */
enum {
    CTR_STEP_OS, CTR_STEP_IRQ, CTR_STEP_VRAM, CTR_STEP_TASKS, CTR_STEP_BG,
    CTR_STEP_SYSTEMS, CTR_STEP_FIELD, CTR_STEP_BLOCKS, CTR_STEP_MAP,
    CTR_STEP_ACTORS, CTR_STEP_FX, CTR_STEP_FIFO,
    CTR_STEP_CONTROL, CTR_STEP_SUBSCREEN, CTR_STEP_MOTION, CTR_STEP_FIELD_TASKS,
    CTR_STEP_MAP_UPDATE,
    CTR_STEP_PROCESS, CTR_STEP_SOUND, CTR_STEP_SCRIPT, CTR_STEP_ANIM,
    CTR_STEP_STAGE, CTR_STEP_CELLS, CTR_STEP_PARTICLES, CTR_STEP_COUNT
};
extern int ctr_collect;
int ctr_step_switch(int next, unsigned bytes);
void ctr_step_halt(void);
void ctr_step_resume(void);
void ctr_step_poll(unsigned long long start);

/* One check per marked region. No clock, counter or function call when off.
 * FIFO markers apply to whole lists, never individual words or vertices. */
#define CTR_STEP_BEGIN(label, kind, bytes) \
    const int label = ctr_collect ? ctr_step_switch((kind), (bytes)) : -1
#define CTR_STEP_END(label) \
    do { if ((label) >= 0) ctr_step_switch((label), 0); } while (0)
