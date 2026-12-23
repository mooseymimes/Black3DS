/* Process entry point. Keep libctru's native ABI separate from the game ABI. */
#include <3ds.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "present/present.h"
#ifdef CTR_CARDS
#include "slots/store.h"
#endif

#define ROOT "sdmc:/3ds/Black3DS"
#ifdef CTR_BENCHMARK
#define PROFILE ROOT "/benchmark"
/* Reject other saves instead of sending scripted button presses into an
 * unknown scene. Read only the dedicated test fixture before any playback. */
static bool route_fixture(void)
{
    FILE *f=fopen(PROFILE "/saves/pokeblack.sav","rb");
    if (!f) return false;
    unsigned hash=2166136261u;
    unsigned char buf[4096];
    unsigned n=0;
    while (n<524288 && fread(buf,1,sizeof buf,f)==sizeof buf) {
        for (unsigned j=0;j<sizeof buf;++j) hash=(hash^buf[j])*16777619u;
        n+=sizeof buf;
    }
    bool ok=n==524288 && fgetc(f)==EOF && !ferror(f) && hash==0x0cda5385u;
    fclose(f);
    return ok;
}
#else
#define PROFILE ROOT
#endif
u32 __stacksize__ = 1024 * 1024;
/* Supplying only the linear size made libctru request a 0x063b9000
 * normal heap on a New 3DS. The kernel rejected it before main(). */
/* system/host_vm.c takes about 4.7 MiB beside this for the DS's main RAM.
 * Together they stay under the 36 MiB both consoles have always granted. */
u32 __ctru_heap_size = 31 * 1024 * 1024;
u32 __ctru_linear_heap_size = 8 * 1024 * 1024;
#include "pica/render.inc"
#include "present/gx/lcd.inc"
#include "system/fsretry/sprint.inc"
#include "telemetry.inc"
#include "pica/field.inc"

extern int black_game_main(int argc, char **argv);

static int startup_error(const char *message)
{
    consoleInit(GFX_BOTTOM, NULL);
    printf("\x1b[2J\x1b[2;2HBlack3DS\n\n%s\n\nPress START to close.\n", message);
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gspWaitForVBlank();
    }
    return 1;
}

int main(void)
{
    char *args[] = { "Black3DS", "--data-root", ROOT "/extract/data",
                     "--profile-dir", PROFILE, "--window", NULL, NULL, NULL };

    gfxInit(GSP_RGBA8_OES, GSP_RGBA8_OES, false);
    atexit(gfxExit);
    ctr_present_home_init();
    osSetSpeedupEnable(true);
    link_open();
    if (chdir(ROOT) != 0 || access(ROOT "/extract/arm9_dec.bin", R_OK) ||
        access(ROOT "/extract/data/a/0/0/2", R_OK)) {
        stream_line("CTR missing game data. Copy 3ds/Black3DS/extract to the SD card first.\n");
        return startup_error("Copy the entire Black3DS folder to\nsdmc:/3ds/ including extract/.");
    }
#ifdef CTR_BENCHMARK
    hidScanInput();
    ctr_bench_reference=!!(hidKeysHeld() & KEY_L) || !access(PROFILE "/reference",R_OK);
    if (chdir(PROFILE) || !route_fixture()) {
        stream_line("CTR benchmark requires isolated town fixture\n");
        return startup_error("Benchmark needs the town test save in\nBlack3DS/benchmark/saves/.");
    }
    ctr_sd_log=1;
    const char *log=ctr_bench_reference ? PROFILE "/reference.log" : PROFILE "/atlas.log";
#else
    /* fps30 controls scheduling only. Do not open, create or truncate
     * the SD log for normal launches or for a 3dslink-only session. */
    ctr_sd_log=!access("timings",R_OK) || (!ctr_netlaunch && !access("diagnostics",R_OK));
    const char *log=ROOT "/boot.log";
#endif
    if (ctr_sd_log && !freopen(log, "w", stderr)) {
        stream_line("CTR cannot open boot.log for writing. Check SD card.\n");
        return startup_error("Cannot write boot.log.\nCheck the SD card.");
    }
    if (ctr_sd_log) setvbuf(stderr, NULL, _IONBF, 0);
    fprintf(stderr, "Black3DS heap=%lu KiB linear=%lu KiB spare=%lu KiB\n",
            envGetHeapSize()/1024, envGetLinearHeapSize()/1024, ctr_spare_kib());
    mkdir(PROFILE "/saves", 0777);
#ifdef CTR_CARDS
    /* Finish an interrupted publication before the game opens the chip. */
    if (!cards_recover())
        return startup_error("Save recovery failed. Keep saves/\nintact and check the SD card.");
#endif
#ifdef CTR_BENCHMARK
    bool newer=false;
    if (R_FAILED(APT_CheckNew3DS(&newer))) return startup_error("Cannot identify hardware.");
    ctr_collect=1;
    ctr_event("benchmark town v1",ctr_bench_reference,newer);
#endif
    if (ctr_netlaunch) {
        fprintf(stderr,"CTR wireless profiling, log connection %s\n",link_fd>=0 ? "ready" : "unavailable");
        stream_line("CTR data found. Loading the game.\n");
    }
    setenv("BW_DS_IDENTITY", "0", 1);
    setenv("BW_SAVE_DIR", PROFILE "/saves", 1);
    int argc = 6;
#ifndef CTR_BENCHMARK
    /* QA playback is opt-in, using Eidos' timed button/touch file format. */
    if (!ctr_netlaunch && !access("diagnostics", R_OK) && !access("input.txt", R_OK)) {
        args[argc++] = "--input";
        args[argc++] = ROOT "/input.txt";
    }
#endif
    /* Keep capture sessions synchronous. Wireless-only reports never
     * allocate a thread or submit writes to the local stream. */
    if (CTR_CADENCE_ACTIVE && ctr_sd_log
#ifndef CTR_BENCHMARK
        && (ctr_netlaunch || access("diagnostics",R_OK))
#endif
    ) report_start();
    int result = black_game_main(argc, args);
    sprint_stop();
    ctr_flush_load_events();
    report_stop();
    fprintf(stderr, "Boot returned %d\n", result);
    if (result) {
        stream_line("CTR game initialization failed. Enable timings for an SD log.\n");
        return startup_error(ctr_sd_log ? "Game initialization failed.\nSee Black3DS/boot.log." :
                             "Game initialization failed.\nEnable timings for an SD log.");
    }
    return 0;
}
