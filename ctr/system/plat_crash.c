/* Eidos panic context and the native 3DS exception reporter. */
#include "plat_crash.h"

#include <3ds/thread.h>
#include <stdio.h>

static void (*report_context)(void);
static bool installed;
static u8 exception_stack[8192] CTR_ALIGN(8);

void bw_plat_crash_context(void (*fn)(void))
{
    report_context = fn;
}

void bw_plat_crash_context_run(void)
{
    if (report_context)
        report_context();
}

void bw_plat_crash_install(void)
{
    /* The kernel can dispatch faults to a user handler on supported
     * consoles. Do not call stdio or acquire game locks from that path. */
    threadOnException(ERRF_ExceptionHandler,
                      exception_stack + sizeof(exception_stack),
                      WRITE_DATA_TO_HANDLER_STACK);
    installed = true;
}

int bw_plat_crash_installed(void) { return installed; }

void bw_plat_backtrace(void)
{
    /* sdk/panic.c already wrote the game context to eidos_crash.log.
     * Optimized ARM builds do not preserve a walkable frame chain. */
    u32 id;
    if (R_SUCCEEDED(svcGetThreadId(&id, CUR_THREAD_HANDLE)))
        fprintf(stderr, "3DS thread %lu, system tick %llu\n",
                (unsigned long)id, (unsigned long long)svcGetSystemTick());
}

/* The desktop sampling profiler and watchdog are optional diagnostics.
 * DS data and code relocations are resolved at load time. */
void bw_plat_console_open(void) {}
void bw_plat_sampler_start(void) {}
void bw_plat_crash_code_resolver(BwCodeResolver resolve) { (void)resolve; }
void bw_plat_watchdog(unsigned seconds, unsigned long long (*progress)(void))
{
    (void)seconds;
    (void)progress;
}
