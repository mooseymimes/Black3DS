"""Exercise the generated menu dispatcher without a console or a live save."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def check(workspace):
    text = (workspace / "build/dsaddr/game/arm9/procsys.c").read_text()

    def function(signature):
        result = re.findall(r"^" + re.escape(signature) + r"\([^;{}]*\)\s*\{.*?^\}",
                            text, re.MULTILINE | re.DOTALL)
        if len(result) != 1:
            raise ValueError(f"Expected one definition of {signature}")
        return result[0]

    dispatch = function("static inline ProcFunc ctr_proc_callback")
    step = function("u32 PROCSYS_StepProc")
    harness = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
typedef uint32_t u32;
typedef uintptr_t uptr;
typedef struct Proc Proc;
typedef u32 (*ProcFunc)(Proc *, u32 *, void *, void *);
typedef struct { ProcFunc init, main, end; } ProcData;
struct Proc { const ProcData *data; u32 overlayId, seq, subSeq; void *procWork, *work; };
static u32 active, calls, lookups;
static void GF_OVERLAY_Load(u32 id) { assert(!active); active = id; }
static void GF_OVERLAY_Unload(u32 id) { assert(active == id); active = 0; }
static void bw_panic(const char *what, u32 address, const char *why) { abort(); }
static u32 first(Proc *p, u32 *seq, void *a, void *b) {
    assert(active == 111 && p->seq == ++calls);
    return 1;
}
static u32 second(Proc *p, u32 *seq, void *a, void *b) {
    assert(active == 136 && p->seq == ++calls);
    return 1;
}
static void (*bw_ovl_code_entry(u32 value))(void) {
    assert(active && value == 0x021c3cc1u + 4 * calls);
    ++lookups;
    return active == 111 ? (void (*)(void))first : (void (*)(void))second;
}
""" + dispatch + "\n" + step + r"""
static void run(u32 id, const ProcData *table, u32 expected) {
    Proc proc = { .data = table, .overlayId = id };
    calls = lookups = 0;
    assert(PROCSYS_StepProc(&proc) == 0);
    assert(PROCSYS_StepProc(&proc) == 0);
    assert(PROCSYS_StepProc(&proc) == 1);
    assert(calls == 3 && lookups == expected);
}
int main(void) {
    const ProcData guest = { (ProcFunc)0x021c3cc1u, (ProcFunc)0x021c3cc5u, (ProcFunc)0x021c3cc9u };
    const ProcData native = { first, first, first };
    /* Trainer Card uses a child process with its overlay already loaded. */
    active = 111;
    run(UINT32_MAX, &guest, 3);
    assert(active == 111);
    GF_OVERLAY_Unload(111);
    /* A different overlay can use the same DS addresses. */
    run(136, &guest, 3);
    assert(!active);
    run(111, &native, 0);
    assert(!active);
}
"""
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / "process"
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Werror", "-O2", "-no-pie",
                        "-x", "c", "-", "-o", exe], input=harness, text=True, check=True)
        subprocess.run([exe], cwd=temp, check=True)
    print("Menu init, main and exit passed for shared overlay addresses and native callbacks")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
