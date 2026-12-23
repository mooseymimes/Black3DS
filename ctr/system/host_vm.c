/* The DS's main RAM is one 16 MiB range here (sdk/dsmem.c), the size a DSi
 * has. This game runs as on a DS, which has 4 MiB. Its code turns an address
 * into a host pointer once and walks on from there, so the range must stay in
 * one piece, but only the parts in use need memory behind them:
 *   - the first 4 MiB, where the game builds its heaps, and two pieces more
 *     for the 32 bytes of data at 0x02400000 and a copy that runs past them;
 *   - 320 KiB at 0x02700000: data of the DSi's part, which gets addresses at
 *     the start even though its code never runs;
 *   - 128 KiB around 0x027FFD9C, the DS's exception vector, set at the start;
 *   - the last 128 KiB: DTCM and the system area at 0x02FFxxxx;
 *   - any other 64 KiB piece when it is first asked for (bw_vm_commit).
 * The rest would have been 11 MiB of zeros taken from the game's heap. */
#include "host_vm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <3ds/result.h>
#include <3ds/svc.h>
#include <3ds/synchronization.h>

/* Above the largest heap, inside the area the kernel allows (it ends at
 * 0x0E000000). No DS address starts with 0x0C. */
#define ROOM_AT 0x0C000000u
enum {
    PIECE = 64 * 1024, PIECES = 256, ROOM = PIECE * PIECES,
    LOW = 4 * 1024 * 1024 / PIECE + 2, DSI = 0x70, DSI_END = 0x75,
    VECTOR = 0x7F, VECTOR_END = 0x81, TOP = PIECES - 2
};

static bool taken, backed[PIECES];
static LightLock lock;
static void __attribute__((constructor)) init_lock(void) { LightLock_Init(&lock); }

static u8 *piece_at(unsigned n) { return (u8 *)(uintptr_t)(ROOM_AT + n * PIECE); }

/* Gives pieces [first, last) memory. Several at once cost one kernel call. */
static int back(unsigned first, unsigned last)
{
    int bad = 0;
    LightLock_Lock(&lock);
    while (first < last && !bad) {
        unsigned end = first;
        if (backed[first]) { ++first; continue; }
        while (end < last && !backed[end]) ++end;
        u32 got;
        const u32 bytes = (end - first) * PIECE;
        if (R_FAILED(svcControlMemory(&got, (u32)(uintptr_t)piece_at(first), 0, bytes,
                                      MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE))) {
            bad = -1;
            break;
        }
        memset(piece_at(first), 0, bytes);
        for (; first < end; ++first) backed[first] = true;
    }
    LightLock_Unlock(&lock);
    return bad;
}

void *bw_vm_reserve(size_t size)
{
    if (taken || size != ROOM)
        return calloc(1, size);
    if (back(0, LOW) || back(DSI, DSI_END) || back(VECTOR, VECTOR_END) || back(TOP, PIECES))
        return NULL;
    taken = true;
    return piece_at(0);
}

void *bw_vm_reserve_at(size_t addr, size_t size)
{
    (void)addr;
    (void)size;
    return NULL;
}

int bw_vm_relaunch_reserved(const size_t *addr, const size_t *size, int count,
                            int *status)
{
    (void)addr;
    (void)size;
    (void)count;
    (void)status;
    return 0;
}

static bool in_room(const void *p, size_t size)
{
    const uintptr_t at = (uintptr_t)p - ROOM_AT;
    return taken && at < ROOM && size <= ROOM - at;
}

int bw_vm_commit(void *p, size_t size)
{
    if (!in_room(p, size) || !size)
        return p != NULL ? 0 : -1;
    const unsigned at = (uintptr_t)p - ROOM_AT;
    const unsigned first = at / PIECE, last = (at + size - 1) / PIECE + 1;
    bool ready = true;
    for (unsigned n = first; n < last; ++n) ready &= backed[n];
    if (ready)
        return 0;
    /* Not expected in play: bring the address to the log. */
    fprintf(stderr, "Memory: DS address %08x needed %u KiB more\n",
            0x02000000u + at, (last - first) * PIECE / 1024);
    return back(first, last);
}

void bw_vm_discard(void *p, size_t size)
{
    if (!in_room(p, size)) {
        memset(p, 0, size);
        return;
    }
    /* Whole pieces only ever come through here, and stay for the next run. */
    const unsigned at = (uintptr_t)p - ROOM_AT;
    for (unsigned n = at / PIECE; n < (at + size) / PIECE; ++n)
        if (backed[n]) memset(piece_at(n), 0, PIECE);
}
