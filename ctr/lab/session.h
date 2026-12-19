#ifndef CTR_LAB_SESSION_H
#define CTR_LAB_SESSION_H
#include "lab.h"
#include "battle.h"

/* LS_HOST means the native game is running, on either console. */
enum {
    LS_SETUP, LS_SEARCH, LS_INVITE, LS_WAIT, LS_LAUNCH, LS_HOST,
    LS_DONE, LS_ERROR
};
enum { LAB_SOLO, LAB_HOST, LAB_JOIN };
typedef struct {
    uint8_t format, ai, pool, weather, room, fast;
} LabRules;
typedef struct {
    int phase, outcome;
    const char *error;
    LabRules rules;
    int quick, quick_size, quick_level;
} LabSession;

extern LabSession lab_session;
void lab_begin(unsigned mode, const LabRules *rules, const LabSide sides[2],
               unsigned quick, uint32_t seed);
void lab_session_poll(void);
void lab_accept(const LabSide *team);
void lab_cancel(void);
int lab_room_id(void);
int lab_result_pending(void);
/* Poll once per game update until both views can start this event. */
int lab_scene_ready(unsigned code);
#endif
