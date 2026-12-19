#ifndef CTR_SLOTS_TRADE_H
#define CTR_SLOTS_TRADE_H

#include <stddef.h>
#include <stdint.h>

/* sender is a fresh ID for this move. receiver identifies the destination
 * installation and is stable across retries, slot changes and return trips.
 * Compare fields, never structure padding. */
typedef struct {
    uint64_t sender, receiver;
    uint32_t crc;
} TradeId;

enum TradeMode { TRADE_SEND, TRADE_RECEIVE, TRADE_LOCKED };
enum TradeState {
    TRADE_SCAN, TRADE_CONFIRM, TRADE_WAIT, TRADE_DATA, TRADE_COMMIT,
    TRADE_DONE, TRADE_ERROR
};
typedef struct {
    int state;
    unsigned code, percent;
    const char *message;
} TradeView;

/* Slot numbers start at 1. RECEIVE with slot 0 can acknowledge a prior
 * delivery when all cards are full, but can never accept a new one.
 * Supply a fresh, nonzero nonce for every connection, and a writable
 * 512 KiB buffer kept alive until trade_close (already filled for SEND or
 * LOCKED). Only LOCKED takes a non-null resume ID. Returns 1 if started. */
int trade_start(int mode, int slot, const TradeId *resume, uint64_t nonce, uint8_t *raw);
void trade_tick(int accept, int cancel);
const TradeView *trade_view(void);
void trade_close(void);
uint32_t trade_crc(const void *data, size_t size);

/* Synchronous storage operations. Only return 1 after durable success.
 * Staged bytes have no ownership and are disposable until publish.
 * Publish must leave a receipt recoverable even after subsequent trades. */
uint64_t slot_trade_token(void);
int slot_trade_received(const TradeId *id); /* 1 found, 0 absent, -1 I/O error */
int slot_trade_stage(int slot, const TradeId *id, const uint8_t *raw);
int slot_trade_lock(int slot, const TradeId *id);
int slot_trade_publish(int slot, const TradeId *id);
int slot_trade_finish(int slot, const TradeId *id);

#endif
