#ifndef BLACK3DS_SLOT_METADATA_H
#define BLACK3DS_SLOT_METADATA_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t SlotStatus;
enum { SLOT_BAD, SLOT_BLANK, SLOT_VALID };

typedef struct {
    char trainer[16];                  /* Printable ASCII for the card font. */
    uint16_t trainer_id, hours, dex;   /* Public ID, play time, species caught. */
    uint16_t species[6];
    uint8_t minutes, badges, count;    /* Badges earned and party size. */
    uint8_t gender;                    /* 0 male, 1 female. */
    uint8_t eggs;                      /* Party bitmask. Eggs hide species and level. */
    uint8_t level[6];
} SlotMeta;

/* Inspect an exact 512 KiB Black image without touching the live game.
 * SLOT_BLANK is reserved for all-zero or all-FF images. Treat other unreadable
 * files as occupied. Metadata is cleared on failure. out may be NULL. */
SlotStatus slot_metadata(const void *raw, size_t size, SlotMeta *out);

#endif
