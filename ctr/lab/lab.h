#ifndef CTR_LAB_H
#define CTR_LAB_H
#include "teams.h"

/* The host resolves both rosters. Both engines use canonical side IDs
 * (host 0, guest 1) regardless of which trainer owns the near camera. */
typedef struct {
    LabMon team[2][6];
    uint32_t seed;
    uint8_t count[2], format, ai, party, local, guest, weather, room, fast;
} LabMatch;

extern LabMatch lab_match;
void lab_battle_launch(void);
int lab_party_count(void);
void lab_battle_done(int outcome);
int lab_title_tick(int active);
#endif
