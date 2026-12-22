"""python3 test.py [eidos tree]: battles at ever new addresses, on the real wrapper.

The unpatched wrapper must lose the player's choice, the patched one never."""
from pathlib import Path
import os, re, shutil, subprocess, sys, tempfile
sys.path.insert(0, str(Path(__file__).parent))
from patch import patch

tree = Path(sys.argv[1] if len(sys.argv) > 1 else os.environ.get("EIDOS_SOURCE", Path(__file__).parents[3] / ".tools/eidos"))
name = "stubs/ov/patch_ov093_btl_client_auto.c"
main = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static int asked[2];
static int player(BtlClient *c, int *s) { (void)c; (void)s; ++asked[0]; return 1; }
static int other(BtlClient *c, int *s) { (void)c; (void)s; ++asked[1]; return 1; }
const BtlCommandEntry gBtlClientCommandTable[15] = { { CMD_SELECT_ACTION, 0, 0, { player, other, 0 } } };
int bw_ui_battle_auto(void) { return 0; }
int main(void)
{
    static unsigned char room[64][0x400] __attribute__((aligned(16)));
    unsigned lost = 0, turns = 0, first = 0;
    srand(1);
    for (unsigned battle = 0; battle < 20000; ++battle) {
        unsigned n = 2 + rand() % 3, at[4];
        for (unsigned i = 0; i < n; ++i) {
        again:
            at[i] = rand() % 64;
            for (unsigned j = 0; j < i; ++j) if (at[j] == at[i]) goto again;
            memset(room[at[i]], 0, sizeof room[0]);
            room[at[i]][CL_KIND] = i != 0;
        }
        for (unsigned t = 0; t < 4; ++t, ++turns) {
            BtlClientStepFn fn[4];
            int state = 0, flag;
            for (unsigned i = 0; i < n; ++i) fn[i] = BTL_CLIENT_FindCommandStepFn((BtlClient *)room[at[i]], CMD_SELECT_ACTION, &flag);
            asked[0] = asked[1] = 0;
            for (unsigned i = 0; i < n; ++i) assert(fn[i]((BtlClient *)room[at[i]], &state));
            if (asked[0] != 1 || asked[1] != (int)n - 1) { if (!lost++) first = battle + 1; }
        }
    }
    printf("%u of %u turns lost a choice", lost, turns);
    if (lost) printf(", first in battle %u", first);
    puts("");
    return lost != 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    for fixed in (False, True):
        target = d / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tree / name, target)
        if fixed:
            patch(d); once = target.read_text(); patch(d)
            assert target.read_text() == once
        elif "g_wrap_count" in target.read_text():
            continue        # an already patched tree has no reference
        c = d / "t.c"
        s = target.read_text()
        # Everything else the file calls is never reached here.
        stubs = ""
        for ret, fn, args in re.findall(r"^extern ([\w ]+?[ *]+)(\w+)\(([^;]*?)\);", s, re.M):
            if fn != "bw_ui_battle_auto":
                stubs += f"{ret}{fn}({args.replace(chr(10), ' ')}) {{ __builtin_trap(); }}\n"
        stubs = re.sub(r"(void bw_gimmick_ui_clear\(void\)) \{ __builtin_trap\(\); \}", r"\1 { }", stubs)
        stubs = re.sub(r"(int BTL_MAIN_GetCompetitor|u32 BTL_MAIN_GetCompetitor)\((.*?)\) \{ __builtin_trap\(\); \}", r"\1(\2) { return 0; }", stubs)
        c.write_text(s + stubs + main)
        subprocess.run(["gcc", "-std=gnu11", "-O2", "-w", "-fsanitize=address,undefined", str(c), "-o", str(d / "t")], check=True)
        r = subprocess.run([str(d / "t")], capture_output=True, text=True)
        print("patched: " if fixed else "original:", r.stdout.strip(), r.stderr[:400])
        assert r.returncode == (0 if fixed else 1)
