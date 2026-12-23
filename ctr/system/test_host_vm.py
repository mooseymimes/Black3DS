"""Run sdk/host_vm.c on the PC with a fake kernel that maps real pages.

Pages the port did not ask for stay unmapped, so touching one is a crash
here, as on the console. The memory limit is the one the consoles grant."""
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
TYPES = r"""#pragma once
#include <stdint.h>
#include <pthread.h>
typedef uint8_t u8; typedef uint32_t u32; typedef int32_t s32; typedef int Result;
#define R_FAILED(x) ((x) < 0)
typedef pthread_mutex_t LightLock;
static inline void LightLock_Init(LightLock *l) { pthread_mutex_init(l, NULL); }
static inline void LightLock_Lock(LightLock *l) { pthread_mutex_lock(l); }
static inline void LightLock_Unlock(LightLock *l) { pthread_mutex_unlock(l); }
enum { MEMOP_ALLOC = 3 }; enum { MEMPERM_READ = 1, MEMPERM_WRITE = 2 };
Result svcControlMemory(u32 *out, u32 at, u32 from, u32 size, int op, int perm);
"""
TEST = r"""
#include "host_vm.h"
#include <3ds/svc.h>
#include <assert.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

enum { KB = 1024, MB = 1024 * KB };
static u32 spare, calls;
Result svcControlMemory(u32 *out, u32 at, u32 from, u32 size, int op, int perm)
{
    assert(op == MEMOP_ALLOC && perm == 3 && !from && !(at & 0xfff) && !(size & 0xfff));
    assert(at >= 0x08000000u + 31 * MB && at + size <= 0x0E000000u);
    ++calls;
    if (size > spare) return -1;
    void *p = mmap((void *)(uintptr_t)at, size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != (void *)(uintptr_t)at) return -2; /* already taken, as on the console */
    memset(p, 0xA5, size);                     /* never count on zeros */
    spare -= size; *out = at;
    return 0;
}

static sigjmp_buf out;
static void caught(int s) { (void)s; siglongjmp(out, 1); }
static int touches(volatile unsigned char *p)
{
    if (sigsetjmp(out, 1)) return 0;
    (void)*p;
    return 1;
}
static void *racer(void *p) { return (void *)(intptr_t)bw_vm_commit(p, 128 * KB); }

int main(void)
{
    signal(SIGSEGV, caught); signal(SIGBUS, caught);
    /* Too little memory: say so instead of handing out a broken range. */
    spare = 1 * MB;
    assert(!bw_vm_reserve(16 * MB));

    spare = 5 * MB;
    unsigned char *ram = bw_vm_reserve(16 * MB);
    assert(ram);
    const u32 used = 5 * MB - spare;
    printf("main RAM takes %u KiB, not %u\n", used / KB, 16 * MB / KB);
    assert(used == (4 * MB + 128 * KB) + 320 * KB + 128 * KB + 128 * KB);
    /* With the 31 MiB heap: no more than the 36 MiB heap that ran before. */
    assert(31 * MB + used <= 36 * MB);

    /* The DS's 4 MiB, the DSi's data and the system area: there and zero. */
    for (u32 i = 0x700000; i < 0x750000; ++i) assert(!ram[i]);
    for (u32 i = 0; i < 4 * MB + 128 * KB; ++i) assert(!ram[i]);
    for (u32 i = 0xFE0000; i < 16 * MB; ++i) assert(!ram[i]);
    memset(ram, 0x11, 4 * MB);
    memset(ram + 0xFE0000, 0x22, 128 * KB);
    /* Everything else really has no memory. */
    for (u32 i = 4 * MB + 128 * KB; i < 0xFE0000; i += 4 * KB)
        assert(touches(ram + i) == ((i >= 0x700000 && i < 0x750000) || (i >= 0x7F0000 && i < 0x810000)));

    /* Asking again for what is there costs nothing and keeps the contents. */
    u32 before = calls;
    assert(!bw_vm_commit(ram, 4 * MB) && !bw_vm_commit(ram + 0xFF0000, 64 * KB));
    assert(calls == before && ram[5] == 0x11 && ram[0xFFFFFF] == 0x22);

    /* An unexpected address gets its own piece, and nothing around it. */
    assert(!bw_vm_commit(ram + 0x900000, 64 * KB));
    assert(ram[0x900000] == 0 && ram[0x90FFFF] == 0);
    assert(!touches(ram + 0x8FFFFF) && !touches(ram + 0x910000));
    /* A request over a piece that is there fills the gaps around it. */
    ram[0x900000] = 7;
    assert(!bw_vm_commit(ram + 0x8F0000, 192 * KB));
    assert(ram[0x900000] == 7 && ram[0x8F0000] == 0 && ram[0x91FFFF] == 0);

    /* Two threads asking at once: both succeed. */
    for (u32 n = 0; n < 1; ++n) {
        pthread_t t[4]; void *bad;
        for (int i = 0; i < 4; ++i) pthread_create(&t[i], NULL, racer, ram + 0xB00000);
        for (int i = 0; i < 4; ++i) { pthread_join(t[i], &bad); assert(!bad); }
    }

    /* A reset clears it all without touching what was never there. */
    bw_vm_discard(ram, 16 * MB);
    for (u32 i = 0; i < 4 * MB + 64 * KB; ++i) assert(!ram[i]);
    assert(!ram[0x900000] && !ram[0xFFFFFF] && !touches(ram + 0x500000));

    /* Out of memory for one more piece: an error, never a bad pointer. */
    spare = 0;
    assert(bw_vm_commit(ram + 0xA00000, 64 * KB) == -1 && !touches(ram + 0xA00000));
    spare = 64 * KB;
    assert(!bw_vm_commit(ram + 0xA00000, 64 * KB) && !ram[0xA00000]);

    /* Other blocks are ordinary memory, as before. */
    unsigned char *other = bw_vm_reserve(64 * KB);
    assert(other && !other[100] && !bw_vm_commit(other, 64 * KB) && bw_vm_commit(NULL, 1) == -1);
    other[3] = 9; bw_vm_discard(other, 64 * KB); assert(!other[3]);
    assert(!bw_vm_reserve_at(0x02000000, 16 * MB));
    puts("host_vm: ok");
    return 0;
}
"""
HEADER = """#pragma once
#include <stddef.h>
void *bw_vm_reserve(size_t); void *bw_vm_reserve_at(size_t, size_t);
int bw_vm_relaunch_reserved(const size_t *, const size_t *, int, int *);
int bw_vm_commit(void *, size_t); void bw_vm_discard(void *, size_t);
"""
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "3ds").mkdir()
    (tmp / "3ds/svc.h").write_text(TYPES)
    (tmp / "3ds/result.h").write_text('#include "svc.h"\n')
    (tmp / "3ds/synchronization.h").write_text('#include "svc.h"\n')
    (tmp / "host_vm.h").write_text(HEADER)
    (tmp / "test.c").write_text(TEST)
    subprocess.run(["gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
                    "-fno-sanitize-recover=all", "-I", tmp, tmp / "test.c", HERE / "host_vm.c",
                    "-o", tmp / "test", "-pthread"], check=True)
    subprocess.run([tmp / "test"], check=True, timeout=50)
