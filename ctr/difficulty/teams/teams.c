/* These two imports are renamed solely in the ARM9 trainer party builder.
 * Match TPOKE_DATA_ReadRecord and TPOKE_DATA_ReadParty's u32/void * ABI.
 * The pause menu can only change difficulty in the field, outside setup. */
#include <string.h>
#include "telemetry.h"
#include "ctr_trainer_data.h"

extern unsigned ctr_difficulty;
extern void TPOKE_DATA_ReadRecord(unsigned id, void *out);
extern void TPOKE_DATA_ReadParty(unsigned id, void *out);

static int upgraded(unsigned id)
{
    return (ctr_difficulty == 2 || ctr_difficulty == 3) && id != 0 &&
           id < sizeof(ctr_offsets) / sizeof(ctr_offsets[0]);
}

void ctr_trainer_record(unsigned id, void *out)
{
    if (!upgraded(id)) {
        TPOKE_DATA_ReadRecord(id, out);
        return;
    }
    memcpy(out, ctr_records + (id - 1) * 20, 20);
}

void ctr_trainer_party(unsigned id, void *out)
{
    if (!upgraded(id)) {
        TPOKE_DATA_ReadParty(id, out);
        return;
    }
    const unsigned start = ctr_offsets[id - 1];
    memcpy(out, ctr_parties + start, ctr_offsets[id] - start);
#ifdef __3DS__
    ctr_event("hard team", id, ctr_difficulty);
#endif
}
