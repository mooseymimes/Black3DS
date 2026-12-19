"""Speed up register traffic, CP polling and SDK copies in a staged Eidos tree."""
from pathlib import Path
import sys


def edit(path, *edits, marker="/* CTR gamefast:"):
    text = path.read_text()
    if marker in text:
        return
    for original, replacement in edits:
        if text.count(original) != 1:
            raise ValueError(f"{path}: unexpected anchor {original!r}")
        text = text.replace(original, replacement)
    path.write_text(text)


def registers(sdk):
    # Use one bit for each 64-byte region, modulo 32. False positives
    # merely take the normal path. A removed hook or alias leaves its bit
    # set until reset, so readers never mutate the acceleration metadata.
    edit(sdk / "dsmem.c",
         ("static int             g_access_count;", """static int             g_access_count;

/* CTR gamefast: quick rejection before walking the two hook tables. */
static u32 ctr_writer_groups, ctr_access_groups;
static int ctr_io_registered;
static inline u32 ctr_group(u32 offset)
{
    return 1u << ((offset >> 6) & 31u);
}"""),
         ("    g_reg_count++;", """    g_reg_count++;
    if (addr < BW_DS_IO_BASE ? BW_DS_IO_BASE - addr < size
                             : addr - BW_DS_IO_BASE < BW_DS_IO_SIZE)
        ctr_io_registered = 1;"""),
         ("    g_hook_count = 0;", """    g_hook_count = 0;
    ctr_writer_groups = ctr_access_groups = 0;
    ctr_io_registered = 0;"""),
         ('    idx = (u32)io_checked(addr, width, "bw_io_hook");',
          '''    idx = (u32)io_checked(addr, width, "bw_io_hook");
    /* Hooks are naturally aligned, so every hook fits one group. */
    if (hook) ctr_writer_groups |= ctr_group(idx);'''),
         ("    g_access_count++;", """    g_access_count++;
    /* The range is half-open. Preserve access-hook draining at sync. */
    for (u32 block = lo >> 6; block <= (hi-1u) >> 6; ++block)
        ctr_access_groups |= 1u << (block & 31u);"""),
         ("    /* A store is at most 4 bytes wide and hooks never overlap one another",
          """    /* Writes need not be aligned. Check both ends before skipping
     * the scan. Preserve the register snapshot even for unhooked stores. */
    if (!(ctr_writer_groups & (ctr_group(idx) | ctr_group(idx+width-1u)))) {
        io_put(io_byte(idx), width, v);
        io_put(&g_io_synced[idx], width, v);
        return;
    }
    /* A store is at most 4 bytes wide and hooks never overlap one another"""),
         ("    e = reg_find(addr);", """    /* Registered objects normally live in main RAM. An object even
     * partially covering the register window restores the priority scan. */
    if (addr-BW_DS_IO_BASE < BW_DS_IO_SIZE && !ctr_io_registered) {
        if (ctr_access_groups & ctr_group(addr)) io_access(addr);
        return g_io_lo + (addr-BW_DS_IO_BASE);
    }
    e = reg_find(addr);"""))


def arithmetic(sdk):
    # FX_WaitDiv / FX_GetDivResult and their square-root equivalents
    # commonly read the same result twice per operation. Keep all writes.
    edit(sdk / "cp.c",
         ("    s64 n, d, q, r;", """    s64 n, d, q, r;
    /* CTR gamefast: cache only the pure arithmetic. Read the current
     * operands and mode and update every observable result every time. */
    static s64 last_n, last_d, last_q, last_r;"""),
         ("""    } else {
        q = n / d;
        r = n % d;
    }""", """    } else if (n == last_n && d == last_d) {
        /* last_d starts at zero, handled by the first branch above. */
        q = last_q;
        r = last_r;
    } else {
        if (mode == 0 && !(n == -2147483647-1 && d == -1)) {
            q = (s32)n / (s32)d;
            r = (s32)n % (s32)d;
        } else {
            q = n / d;
            r = n % d;
        }
        last_n = n;
        last_d = d;
        last_q = q;
        last_r = r;
    }"""),
         ("""    u64 bit = (u64)1 << 62;

    while (bit > v)
        bit >>= 2;""", """    if (!v) return 0;
    /* Start at the highest even bit position in the operand. */
    u64 bit = (u64)1 << ((63u-__builtin_clzll(v)) & ~1u);"""),
         ("    bw_io_write32(BW_REG_SQRT_RESULT, isqrt64(param));", """    static u64 previous;
    static u32 result;
    if (param != previous) {
        result = isqrt64(param);
        previous = param;
    }
    bw_io_write32(BW_REG_SQRT_RESULT, result);"""))


def math_registers(sdk):
    # The divider and square root are polled repeatedly from fixed-point
    # game code. Check for write hooks once per transaction. Never keep
    # pointers across calls or assume that a previous result is still there.
    edit(sdk / "dsmem.c",
         ("volatile u8 *bw_io(u32 addr)", """/* CTR math: DIVCNT through SQRT_PARAM share one 64-byte hook group. */
u8 *ctr_math_regs(u8 **mirror)
{
    if (ctr_writer_groups & ctr_group(0x280u)) return NULL;
    *mirror = g_io_synced;
    return g_io_lo;
}

volatile u8 *bw_io(u32 addr)"""),
         marker="/* CTR math:")
    edit(sdk / "cp.c",
         ("static void divide(void)", """/* CTR math: fixed-size copies avoid alignment and aliasing assumptions. */
extern u8 *ctr_math_regs(u8 **mirror);
#define CP_IDX(reg) (BW_REG_##reg - BW_DS_IO_BASE)
_Static_assert(CP_IDX(DIVCNT) == 0x280u && CP_IDX(SQRT_PARAM) + 8 <= 0x2c0u,
               "CP window changed");
#define CP_LOAD(reg, value) \\
    __builtin_memcpy(&(value), regs + CP_IDX(reg), sizeof(value))
#define CP_STORE(reg, value) do { \\
    __builtin_memcpy(regs + CP_IDX(reg), &(value), sizeof(value)); \\
    __builtin_memcpy(mirror + CP_IDX(reg), &(value), sizeof(value)); \\
} while (0)

static void divide(void)"""),
         ("""    u16 cnt = bw_io_read16(BW_REG_DIVCNT);
    u32 mode = cnt & 3u;
    u64 rn = rd64(BW_REG_DIV_NUMER);
    u64 rd = rd64(BW_REG_DIV_DENOM);""", """    u8 *mirror = NULL, *regs = ctr_math_regs(&mirror);
    u16 cnt;
    u64 rn, rd;
    if (regs) {
        CP_LOAD(DIVCNT, cnt);
        CP_LOAD(DIV_NUMER, rn);
        CP_LOAD(DIV_DENOM, rd);
    } else {
        cnt = bw_io_read16(BW_REG_DIVCNT);
        rn = rd64(BW_REG_DIV_NUMER);
        rd = rd64(BW_REG_DIV_DENOM);
    }
    u32 mode = cnt & 3u;"""),
         ("        if (mode == 0 && !(n == -2147483647-1 && d == -1)) {",
          """        /* FX_Div frequently scales by a tile size (e.g. 0x4000).
         * Bias negative numerators toward zero before arithmetic shift.
         * The product cannot exceed the magnitude of the original n. */
        if (d > 0 && d <= 0x7fffffff && !((u32)d & ((u32)d - 1u))) {
            q = (n + (n < 0 ? d - 1 : 0)) >> __builtin_ctz((u32)d);
            r = n - q * d;
        } else if (mode == 0 && !(n == -2147483647-1 && d == -1)) {"""),
         ("""    wr64(BW_REG_DIV_RESULT, (u64)q);
    wr64(BW_REG_DIV_REM, (u64)r);
    cnt = (u16)(rd == 0 ? (cnt | 0x4000u) : (cnt & ~0x4000u));
    bw_io_write16(BW_REG_DIVCNT, cnt);""", """    cnt = (u16)(rd == 0 ? (cnt | 0x4000u) : (cnt & ~0x4000u));
    if (regs) {
        CP_STORE(DIV_RESULT, q);
        CP_STORE(DIV_REM, r);
        CP_STORE(DIVCNT, cnt);
    } else {
        wr64(BW_REG_DIV_RESULT, (u64)q);
        wr64(BW_REG_DIV_REM, (u64)r);
        bw_io_write16(BW_REG_DIVCNT, cnt);
    }"""),
         ("""    u64 param = rd64(BW_REG_SQRT_PARAM);

    if ((bw_io_read16(BW_REG_SQRTCNT) & 1u) == 0)""", """    u8 *mirror = NULL, *regs = ctr_math_regs(&mirror);
    u64 param;
    u16 cnt;
    if (regs) {
        CP_LOAD(SQRT_PARAM, param);
        CP_LOAD(SQRTCNT, cnt);
    } else {
        param = rd64(BW_REG_SQRT_PARAM);
        cnt = bw_io_read16(BW_REG_SQRTCNT);
    }
    if ((cnt & 1u) == 0)"""),
         ("    bw_io_write32(BW_REG_SQRT_RESULT, result);", """    if (regs)
        CP_STORE(SQRT_RESULT, result);
    else
        bw_io_write32(BW_REG_SQRT_RESULT, result);"""),
         marker="/* CTR math:")


def copies(sdk):
    for unit, name in ((1, "MI_CpuCopy8"), (2, "MIi_CpuCopy16"), (4, "MIi_CpuCopy32")):
        destination = "dstp" if unit == 1 else "destp"
        anchor = f"    u8 *d = (u8 *){destination};"
        # The matched 16- and 32-bit loops use signed lengths rounded up.
        # Any overlap must run through the original ordered copy.
        edit(sdk / "asm" / (name + ".c"),
             ('#include "asmsdk.h"', '#include <string.h>\n#include "asmsdk.h"'),
             (anchor, anchor + f"""
    /* CTR gamefast: the aligned, disjoint case uses the block copier. */
    if (size >= 32u && size <= 0x7ffffffcu && !(((uintptr_t)s | (uintptr_t)d) & 3u)) {{
        const u32 bytes = (size + {unit - 1}u) & ~{unit - 1}u;
        if ((uintptr_t)d - (uintptr_t)s >= bytes && (uintptr_t)s - (uintptr_t)d >= bytes) {{
            memcpy(d, s, bytes);
            return;
        }}
    }}"""))


def translations(sdk):
    # The matched executable calls bw_ds_ptr directly for nearly every
    # register, including consecutive stores to the same geometry port.
    # Cache how to dispatch a translation, never the value or its effects.
    edit(sdk / "dsmem.c",
         ("static int ctr_io_registered;", """static int ctr_io_registered;
/* CTR fastptr: one access callback per 64-byte block of the two
 * register pages. Partial blocks use the exact range search. */
enum { CTR_PORT_BLOCKS = 0x2000 / 64 };
static BwIoAccessHook ctr_ports[CTR_PORT_BLOCKS];
static int ctr_main_alias;"""),
         ("    ctr_io_registered = 0;", """    ctr_io_registered = 0;
    ctr_main_alias = 0;
    memset(ctr_ports, 0, sizeof ctr_ports);"""),
         ("    g_reg_count++;", """    g_reg_count++;
    /* Registered host objects have priority even if an alias covers
     * just one main-RAM byte. Keep fallback active until reset. */
    const uintptr_t main_base = (uintptr_t)g_main, h = (uintptr_t)host;
    if (h < main_base ? main_base-h < size : h-main_base < BW_DS_MAIN_SIZE)
        ctr_main_alias = 1;"""),
         ("    /* Linear: the reverse direction is for the rare place the game keeps an",
          """    if (!ctr_main_alias && h-(uintptr_t)g_main < BW_DS_MAIN_SIZE)
        return BW_DS_MAIN_BASE + (u32)(h-(uintptr_t)g_main);
    /* Linear: the reverse direction is for the rare place the game keeps an"""),
         ("""    size_t i;

    for (i = 0; i < g_reg_count; i++) {
        if (g_reg[i].addr == addr) {
            memmove(&g_reg[i], &g_reg[i + 1u],
                    (g_reg_count - i - 1u) * sizeof(g_reg[0]));
            g_reg_count--;
            return 1;
        }
        if (g_reg[i].addr > addr) {
            break;
        }
    }
    return 0;""", """    /* Overlays can withdraw many entries near the end of the sorted
     * table. Only an exact start address can remove an entry. */
    const long i = reg_floor(addr);
    if (i < 0 || g_reg[i].addr != addr) return 0;
    memmove(&g_reg[i], &g_reg[i + 1u],
            (g_reg_count - (size_t)i - 1u) * sizeof(g_reg[0]));
    --g_reg_count;
    return 1;"""),
         ("void bw_io_access_hook(u32 lo, u32 hi, BwIoAccessHook fn)",
          """static void io_access(u32 addr);
static void ctr_port_partial(u32 addr, int sync)
{
    (void)sync;
    io_access(addr);
}

void bw_io_access_hook(u32 lo, u32 hi, BwIoAccessHook fn)"""),
         ("""    for (u32 block = lo >> 6; block <= (hi-1u) >> 6; ++block)
        ctr_access_groups |= 1u << (block & 31u);""",
          """    for (u32 block = lo >> 6; block <= (hi-1u) >> 6; ++block) {
        ctr_access_groups |= 1u << (block & 31u);
        const u32 start = block << 6, index = (start-BW_DS_IO_BASE) >> 6;
        if (index < CTR_PORT_BLOCKS)
            ctr_ports[index] = start >= lo && start+64u <= hi ? fn : ctr_port_partial;
    }"""),
         ("""void *bw_ds_ptr(u32 addr)
{
    void *p;""", """static void *ctr_ds_slow(u32 addr) __attribute__((noinline));
void *bw_ds_ptr(u32 addr)
{
    const u32 offset = addr-BW_DS_IO_BASE;
    if (offset >= CTR_PORT_BLOCKS*64u || !g_ready || ctr_io_registered)
        return ctr_ds_slow(addr);
    BwIoAccessHook fn = ctr_ports[offset >> 6];
    if (fn) fn(addr, 0);
    return g_io_lo+offset;
}

static void *ctr_ds_slow(u32 addr)
{
    void *p;"""),
         ("""static void vram_current(void)
{
    int b;

    for (b = 0; b < BW_VRAM_BANKS; b++) {
        if (g_io_lo[k_bank_reg[b]] != g_vramcnt_built[b]) {
            bw_vram_remap();
            return;
        }
    }
}""", """static void vram_current(void)
{
    /* Retest all nine control bytes on every access, including stores
     * made through retained pointers. Byte 0x247 controls WRAM, so mask
     * it out and read the final two bank controls from 0x248. */
    const u8 *p = g_io_lo+0x240;
    if ((bw_rd32(p) ^ bw_rd32(g_vramcnt_built)) |
        ((bw_rd32(p+4) ^ bw_rd32(g_vramcnt_built+4)) & 0xffffffu) |
        (bw_rd16(p+8) ^ bw_rd16(g_vramcnt_built+7)))
        bw_vram_remap();
}"""),
         marker="/* CTR fastptr:")


def patch(root):
    sdk = root / "sdk"
    registers(sdk)
    arithmetic(sdk)
    copies(sdk)
    translations(sdk)
    math_registers(sdk)


if __name__ == "__main__":
    patch(Path(sys.argv[1]))
