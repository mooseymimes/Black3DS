/* Read-only card previews for the English Black cartridge layout. */
#include "metadata.h"
#include <stdbool.h>
#include <string.h>

enum {
    BANK = 0x24000, TABLE = 0x23f00, FOOTER = 0x23f8c,
    PARTY = 0x1a, SYSTEM = 0x1b, MISC = 0x34, DEX = 0x37, RECORDS = 0x45
};

static uint16_t read16(const uint8_t *p)
{
    return p[0] | (p[1] << 8);
}

static uint32_t read32(const uint8_t *p)
{
    return read16(p) | ((uint32_t)read16(p + 2) << 16);
}

/* MATH_CalcCRC16CCITT, two nibbles per byte. */
static uint16_t crc16(const uint8_t *p, unsigned size)
{
    static const uint16_t step[16] = {
        0x0000,0x1021,0x2042,0x3063,0x4084,0x50a5,0x60c6,0x70e7,
        0x8108,0x9129,0xa14a,0xb16b,0xc18c,0xd1ad,0xe1ce,0xf1ef
    };
    uint16_t crc = 0xffff;
    while (size--) {
        crc ^= *p++ << 8;
        crc = (crc << 4) ^ step[crc >> 12];
        crc = (crc << 4) ^ step[crc >> 12];
    }
    return crc;
}

static bool footer_ok(const uint8_t *bank)
{
    const uint8_t *f = bank + FOOTER;
    return read32(f + 4) == FOOTER + 16 && read32(f + 8) == 0x31053527 &&
           read16(f + 14) == crc16(bank + TABLE, FOOTER - TABLE);
}

static bool record_ok(const uint8_t *block, unsigned length, uint16_t want)
{
    return read16(block + length + 2) == want && crc16(block, length) == want;
}

/* BACKUP_SYSTEM_Load checks one generation's *entire* table, but each
 * matching record may be in either bank. A partial write can leave the
 * only good copy of a record in the bank with the damaged footer. */
static bool resolve(const uint8_t *bank, const uint8_t *other, const uint8_t **blocks)
{
    /* SAVEDATA_BuildLayout payload sizes in block ID order. The PC uses
     * 24 identical boxes at IDs 1..24. Each payload ends in count and CRC,
     * with the next block aligned to 256 bytes. */
    static const uint16_t lengths[] = {
        0x03e0,
        0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,
        0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,
        0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,0x0ff0,
        0x09c0,0x0534,0x0068,0x009c,0x1338,0x07c4,0x0d54,
        0x002c,0x0658,0x0a94,0x01ac,0x03ec,0x005c,0x01e0,0x00a8,
        0x0460,0x1400,0x02a4,0x02dc,0x034c,0x03ec,0x00f8,0x02fc,
        0x0094,0x035c,0x01cc,0x0168,0x00ec,0x01b0,0x001c,0x04d4,
        0x0034,0x003c,0x01ac,0x0b90,0x009c,0x0850,0x0028,0x0284,
        0x0010,0x005c,0x016c,0x0040,0x00fc
    };
    _Static_assert(sizeof lengths / sizeof lengths[0] == RECORDS, "Black save layout");
    unsigned at = 0;
    for (unsigned i = 0; i < RECORDS; i++) {
        unsigned length = lengths[i];
        uint16_t want = read16(bank + TABLE + 2 * i);
        if (record_ok(bank + at, length, want)) blocks[i] = bank + at;
        else if (record_ok(other + at, length, want)) blocks[i] = other + at;
        else return false;
        at += (length + 4 + 255) & ~255u;
    }
    return at == TABLE;
}

/* Party records use the same field encoding as poke_tool_types.h and
 * Eidos save_species.c. Decode into scratch space only. */
static uint16_t next_mask(uint32_t *state)
{
    *state = *state * 0x41c64e6du + 0x6073u;
    return *state >> 16;
}

static void preview_member(const uint8_t *mon, SlotMeta *m, unsigned slot)
{
    /* Positions of blocks A (species) and B (egg flag). */
    static const uint8_t a[24] = {0,0,0,0,0,0,1,1,2,3,2,3,1,1,2,3,2,3,1,1,2,3,2,3};
    static const uint8_t b[24] = {1,1,2,3,2,3,0,0,0,0,0,0,2,3,1,1,3,2,2,3,1,1,3,2};
    uint32_t pid = read32(mon), flags = read16(mon + 4);
    uint16_t check = read16(mon + 6), sum = 0, words[64];
    uint32_t state = check;
    for (unsigned i = 0; i < 64; i++) {
        words[i] = read16(mon + 8 + 2 * i);
        if (!(flags & 2)) words[i] ^= next_mask(&state);
        sum += words[i];
    }
    unsigned order = ((pid >> 13) & 31) % 24;
    if (sum != check || (flags & 4) || (words[16 * b[order] + 9] & 0x4000)) {
        m->eggs |= 1u << slot;
        return;
    }
    uint16_t species = words[16 * a[order]];
    if (!species || species > 649) return;
    m->species[slot] = species;
    uint8_t level = mon[0x8c];
    if (!(flags & 1)) {
        /* Status occupies two halfwords before the level byte. */
        next_mask(&pid);
        next_mask(&pid);
        level ^= next_mask(&pid);
    }
    if (level <= 100) m->level[slot] = level;
}

/* The menu uses the port's uppercase, fixed-width label font. */
static char display_char(uint16_t c)
{
    if (c >= 0xff01 && c <= 0xff5e) c -= 0xfee0;
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return (char)c;
    if (c >= 0xc0 && c <= 0xff)
        return "AAAAAAACEEEEIIIIDNOOOOO?OUUUUYPSAAAAAAACEEEEIIIIDNOOOOO/OUUUUYPY"[c - 0xc0];
    if (c == 0x2019) return 39;
    if (c == 0x3000) return ' ';
    return c && c < 128 && strchr(" .-'/:%", c) ? (char)c : '?';
}

static unsigned bit_count(uint8_t v)
{
    unsigned count = 0;
    for (; v; v &= v - 1) ++count;
    return count;
}

SlotStatus slot_metadata(const void *raw, size_t size, SlotMeta *out)
{
    if (out) memset(out, 0, sizeof *out);
    if (!raw || size != 0x80000) return SLOT_BAD;
    const uint8_t *first = raw, *second = first + BANK, *blocks[RECORDS];
    bool a = footer_ok(first), b = footer_ok(second);
    if (!a && !b) {
        if ((*first == 0 || *first == 0xff) && !memcmp(first, first + 1, size - 1))
            return SLOT_BLANK;
        return SLOT_BAD;
    }
    uint32_t n = read32(first + FOOTER), k = read32(second + FOOTER);
    if (b && (!a || (k > n && !(n == 0 && k == UINT32_MAX)))) {
        const uint8_t *temp = first;
        first = second;
        second = temp;
    }
    if (!resolve(first, second, blocks) && !(a && b && resolve(second, first, blocks)))
        return SLOT_BAD;

    const uint8_t *s = blocks[SYSTEM], *party = blocks[PARTY], *dex = blocks[DEX];
    /* SystemData.active means New Game has not completed its first save.
     * Refuse to trade or silently reuse such an image. */
    if (s[0x2c] || s[0x1f] != 21 || s[0x21] > 1 || s[0x26] > 59 ||
        read32(party) != 6 || read32(party + 4) > 6 || read32(dex) != 0xbeefcafe)
        return SLOT_BAD;
    if (!out) return SLOT_VALID;
    for (unsigned i = 0; i < 7; ++i) {
        uint16_t c = read16(s + 4 + 2 * i);
        if (!c || c == 0xffff) break;
        out->trainer[i] = display_char(c);
    }
    out->trainer_id = read16(s + 0x14);
    out->gender = s[0x21];
    out->hours = read16(s + 0x24);
    out->minutes = s[0x26];
    out->badges = bit_count(blocks[MISC][4]);
    for (unsigned i = 0; i < 81; ++i) out->dex += bit_count(dex[8 + i]);
    out->dex += dex[8 + 81] & 1; /* Species 649, excluding padding bits. */
    out->count = party[4];
    for (unsigned i = 0; i < out->count; ++i)
        preview_member(party + 8 + 0xdc * i, out, i);
    return SLOT_VALID;
}
