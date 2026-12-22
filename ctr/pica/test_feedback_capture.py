"""Exhaust capture conversion and exercise deferred VRAM publication on the host."""
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
src = (here / "feedback.inc").read_text()

code = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "system/tempo.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef struct PicaVertex PicaVertex;
typedef struct { void *data; } C3D_Tex;
typedef struct { struct { void *colorBuf; } frameBuf; } C3D_RenderTarget;
static int ctr_collect=1;
int ctr_bench_reference;
enum { pixels=256*192 };
static u32 readback[pixels/2], source[pixels/2];
static u16 bank[pixels] __attribute__((aligned(4)));
static u16 expected[pixels], prior[pixels];
static unsigned split, transfer, fence, invalidated, late;
#define GX_BUFFER_DIM(w,h) ((w)*(h))
#define GX_TRANSFER_IN_FORMAT(x) 1
#define GX_TRANSFER_OUT_FORMAT(x) 2
#define GX_CMDLIST_FLUSH 1
static void C3D_FrameSplit(int flags) { assert(flags==1 && !split++); }
static void C3D_FrameEnd(int flags) { assert(flags==1 && split==transfer); }
static void C3D_SyncDisplayTransfer(void *p,unsigned size,u32 *dst,unsigned n,int flags)
{
    assert(!transfer++ && size==pixels && n==pixels && dst==readback && p==source && flags==3);
    if (!split || late) memcpy(dst,p,sizeof readback);
}
static void C3Di_RenderQueueWaitDone(void)
{
    if (late) { assert(!transfer && !fence++); return; } /* wait, then copy */
    assert(split && transfer && !fence++ && !invalidated);
    memcpy(readback,source,sizeof readback);
}
static void GSPGPU_InvalidateDataCache(void *dst,unsigned bytes)
{
    assert(fence==split && transfer && !invalidated++ && bytes==sizeof bank && dst==readback);
}
""" + src[:src.index("static void release_surface")] + (
    src[src.index("static void feedback_transfer"):src.index("int pica_feedback(")]
) + r"""
static int showing, shows;
static int title_show(C3D_Tex *trail,int append)
{
    assert(append && trail==&fx.history[fx.current^1].tex);
    shows+=showing;
    return showing;
}
static int submit(unsigned char *bank,C3D_Tex *history)
{
    PicaSurface *next=&fx.history[fx.current^1];
""" + src[src.index("    fx.lazy=fx.lazy &&"):] + r"""
static u16 packed(unsigned p)
{
    return 32768u | ((p>>11)&31u) | (((p>>6)&31u)<<5) | (((p>>1)&31u)<<10);
}

int main(void)
{
    C3D_RenderTarget rt={{source}};
    fx.history[0].rt=fx.history[1].rt=&rt;
    for (unsigned p=0;p<65536;++p) {
        unsigned q=(p*173+32767)&65535;
        assert(feedback_pair(p|(q<<16))==(packed(p)|((u32)packed(q)<<16)));
    }
    for (unsigned frame=0;frame<192;++frame) {
        ctr_bench_reference=(frame&3)<2;
        int deferred=!ctr_bench_reference;
        int commit=frame%7!=3;
        int old=fx.current;
        if (fx.history_ok) assert(feedback_matches(bank));
        split=transfer=fence=invalidated=0;
        memcpy(prior,bank,sizeof bank);
        for (unsigned j=0;j<pixels/2;++j) {
            u32 w=j*1664525u+(frame*1013904223u);
            source[j]=w;
            expected[2*j]=packed(w);
            expected[2*j+1]=packed(w>>16);
        }
        submit((u8 *)bank,&fx.history[old].tex);
        assert(split==deferred && transfer==deferred && !fence && !invalidated);
        if (frame%3) {
            pica_feedback_wait();
            pica_feedback_wait();
        }
        assert(!memcmp(bank,prior,sizeof bank));
        if (frame%2) pica_history_display(0);
        pica_feedback_finish(commit);
        pica_feedback_finish(1);
        assert(!fx.pending_bank && !fx.queued && transfer==1 && fence==deferred && invalidated==1);
        assert(fx.current==(old^commit));
        assert(!memcmp(bank,commit ? expected : prior,sizeof bank));
        assert(!memcmp(bank,fx.mirror,sizeof bank));
        assert(ctr_tempo_capture_count()==deferred && !ctr_tempo_capture_count());
    }
    /* Title frames leave the bank alone until something asks for it. The
     * game's own writes in between always win. */
    ctr_bench_reference=0;
    for (unsigned frame=0;frame<96;++frame) {
        const unsigned run=1+frame%4;
        memcpy(prior,bank,sizeof bank);
        for (unsigned k=0;k<run;++k) {
            const int old=fx.current;
            assert(feedback_matches(bank));
            split=transfer=fence=invalidated=0;
            showing=(frame+k)%3!=0; shows=0;
            for (unsigned j=0;j<pixels/2;++j) {
                u32 w=j*1664525u+((frame*8+k+977)*1013904223u);
                source[j]=w;
                expected[2*j]=packed(w);
                expected[2*j+1]=packed(w>>16);
            }
            split=transfer=1;           /* the title's own commands */
            pica_feedback_title(1,0);
            submit((u8 *)bank,&fx.history[old].tex);
            assert(fx.lazy && shows==showing && pica_feedback_shown()==showing && !fx.queued);
            pica_feedback_finish(1);
            assert(fence==!showing && fx.current==(old^1) && fx.stale==(u8 *)bank);
            assert(!memcmp(bank,prior,sizeof bank));
        }
        const int touched=frame%5==4;
        if (touched) { bank[(frame*7919u)%pixels]^=1; memcpy(prior,bank,sizeof bank); }
        split=late=1; transfer=fence=invalidated=0;
        pica_feedback_sync();
        assert(!memcmp(bank,touched ? prior : expected,sizeof bank));
        assert(transfer==!touched && !fx.stale && fx.history_ok==!touched);
        pica_feedback_sync();
        assert(transfer==!touched);
        late=0;
        if (touched) { memcpy(fx.mirror,bank,sizeof bank); fx.history_ok=1; }
    }
    for (unsigned offset=0;offset<sizeof bank;offset+=31) {
        ((u8 *)bank)[offset]^=1;
        assert(!feedback_matches(bank));
        ((u8 *)bank)[offset]^=1;
    }
    bank[pixels-1]^=0x8000;
    assert(!feedback_matches(bank));
    puts("65,536 paired values, 192 deferred/reference captures, 240 title captures and VRAM write detection passed.");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    target = Path(tmp) / "capture"
    subprocess.run(["gcc", "-O3", "-std=gnu11", "-DCTR_BENCHMARK", "-I", here.parent,
                    "-fsanitize=address,undefined", "-no-pie", "-fno-sanitize-recover=all",
                    "-x", "c", "-", "-o", target], input=code, text=True, check=True)
    subprocess.run([target], check=True)
