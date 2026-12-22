/* DS voices played by the 3DS sound chip.
 *
 * snd_hw.c keeps every channel's clock, loop and end exactly as before, so
 * the sequencer, alarms and channel status never notice. What it no longer
 * does is decode and mix a voice the chip can play. It posts dated events
 * here instead, and the NDSP callback applies each one when the main stream
 * reaches that frame. One producer (the driver), one consumer (NDSP). */
#ifndef CTR_VOICES_H
#define CTR_VOICES_H
#include <stdint.h>

typedef struct {
    void *data;                 /* signed PCM the DSP can read             */
    uint32_t intro;             /* samples before the loop, or all         */
    uint32_t loop_at, loop;     /* samples: where the loop starts, length  */
    uint32_t pcm8;
    uint32_t taken;             /* producer: START events posted           */
    volatile uint32_t given;    /* consumer: voices finished with it       */
    volatile uint32_t last;     /* consumer: DSP frame of the last release */
} CtrVoiceWave;

enum { CTR_VOICE_START, CTR_VOICE_SET, CTR_VOICE_STOP };
typedef struct {
    uint32_t time;              /* output frame                            */
    CtrVoiceWave *wave;
    float left, right, rate;
    uint8_t channel, kind;
} CtrVoiceEvent;

enum { CTR_VOICE_RING = 1024, CTR_VOICE_HOLD = 4 };
typedef struct {
    CtrVoiceEvent event[CTR_VOICE_RING];
    volatile uint32_t head, tail;   /* producer, consumer                  */
    volatile uint32_t ticks;        /* DSP frames seen by the callback     */
    uint32_t time;                  /* stream frame of the next mix        */
    int ready;                      /* the chip accepts voices             */
    uint8_t *arena;                 /* linear memory for decoded waves     */
    uint32_t bytes;
} CtrVoiceLink;

typedef struct {
    unsigned chip, cpu;             /* voice-frames on each side           */
    unsigned starts, kept;          /* chip notes, of those already decoded*/
    unsigned samples, evicted;      /* decoded, waves dropped for room     */
    unsigned full, moved;           /* notes left on the CPU, moved back   */
} CtrVoiceStats;
extern CtrVoiceLink ctr_voice;
extern CtrVoiceStats ctr_voice_stats;
extern int ctr_voice_mode;
#endif
