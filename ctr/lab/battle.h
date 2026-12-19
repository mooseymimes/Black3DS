#ifndef CTR_LAB_BATTLE_H
#define CTR_LAB_BATTLE_H

#include <stdint.h>

/* Only send confirmed choices. Recreate the engine's action words locally. */
enum { LAB_MOVE, LAB_CHANGE, LAB_RUN, LAB_FORCED, LAB_DEPLETED };
typedef struct { uint8_t kind, index, target; } LabReply;

typedef struct {
    LabReply actions[2];
    uint8_t count, replace, turn;
    uint32_t check;
} LabCommand;

int lab_send_command(const LabCommand *command);
int lab_recv_command(LabCommand *command);
void lab_sync_error(void);
int lab_disconnected(void);
int lab_ai_active(void);

#endif
