/* Only the fixed timing report is buffered. Calls outside this scope
 * (including boot errors and overlay failures) still go out immediately.
 * Keep stderr itself unbuffered to preserve crash information. */
static int ctr_sd_log;

static struct {
    char text[4096];
    size_t used;
    u64 start;
    unsigned last_us;
    int active;
} ctr_report;

static void ctr_report_flush(void)
{
    if (!ctr_report.used) return;
    ctr_report.text[ctr_report.used]=0;
#ifdef CTR_REPORT_WRITER
    if (ctr_sd_log) report_write(ctr_report.text,ctr_report.used);
#else
    if (ctr_sd_log) fwrite(ctr_report.text,1,ctr_report.used,stderr);
#endif
    stream_line(ctr_report.text);
    ctr_report.used=0;
}

static void ctr_report_begin(void)
{
#if defined(CTR_BENCHMARK) && defined(CTR_LEGACY_REPORT_CONTROL)
    if (ctr_bench_reference) return;
#endif
    ctr_report.start=svcGetSystemTick();
    ctr_report.active=1;
}

static void ctr_report_end(void)
{
    if (!ctr_report.active) return;
    ctr_report_flush();
    ctr_report.active=0;
    u64 dt=svcGetSystemTick()-ctr_report.start;
    ctr_report.last_us=dt>3600ull*SYSCLOCK_ARM11 ? 3600000000u :
        (unsigned)((dt*1000000ull+SYSCLOCK_ARM11/2)/SYSCLOCK_ARM11);
}

static void ctr_report_line(const char *line)
{
    if (ctr_report.active) {
        size_t n=strlen(line);
        if (n>=sizeof ctr_report.text-ctr_report.used) ctr_report_flush();
        if (n<sizeof ctr_report.text) {
            memcpy(ctr_report.text+ctr_report.used,line,n);
            ctr_report.used+=n;
            return;
        }
    }
#ifdef CTR_REPORT_WRITER
    report_drain();
#endif
    if (ctr_sd_log) fputs(line,stderr);
    stream_line(line);
}
