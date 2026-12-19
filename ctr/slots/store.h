#ifndef CTR_CARD_STORE_H
#define CTR_CARD_STORE_H
#include "metadata.h"
#include "trade.h"

enum { CARD_COUNT=3, CARD_BYTES=524288 };
enum { CARD_FREE, CARD_READY, CARD_HELD, CARD_DAMAGED, CARD_ERROR };
typedef struct {
    int state;
    SlotMeta meta;
    TradeId id;
    uint32_t crc;
} Card;

/* All card numbers are one-based, like the game's backup chip. */
int cards_recover(void);
Card card_read(int number, uint8_t *raw);
int card_erase(int number, const Card *shown, uint8_t *raw);
uint64_t card_nonce(void);
#endif
