/* Single producer (the same serialized game code that owns ctr_report).
 * Only the fixed-size periodic SD write runs here. Use the original open
 * stream explicitly, since a libctru thread has its own newlib context.
 * Network calls, formatting and error messages stay on the main path. */
static struct {
    Thread thread;
    LightEvent work, done;
    FILE *file;
    size_t size;
    char text[4096];
    bool pending;
} report_writer;

static void report_worker(void *unused)
{
    (void)unused;
    for (;;) {
        LightEvent_Wait(&report_writer.work);
        if (!report_writer.size) return;
        fwrite(report_writer.text,1,report_writer.size,report_writer.file);
        LightEvent_Signal(&report_writer.done);
    }
}

static void report_drain(void)
{
    if (report_writer.pending) {
        LightEvent_Wait(&report_writer.done);
        report_writer.pending=false;
    }
}

static void report_stop(void)
{
    if (!report_writer.thread) return;
    report_drain();
    report_writer.size=0;
    LightEvent_Signal(&report_writer.work);
    threadJoin(report_writer.thread,U64_MAX);
    threadFree(report_writer.thread);
    report_writer.thread=NULL;
}

static void report_start(void)
{
    LightEvent_Init(&report_writer.work,RESET_ONESHOT);
    LightEvent_Init(&report_writer.done,RESET_ONESHOT);
    report_writer.file=stderr;
    report_writer.thread=threadCreate(report_worker,NULL,16384,0x31,0,false);
    if (report_writer.thread && atexit(report_stop)) report_stop();
}

static void report_write(const char *data,size_t length)
{
    /* At most one report in flight. Never discard a report, even if
     * the card is slow or the report exceeds the fixed slot. */
    report_drain();
    if (!report_writer.thread || length>sizeof report_writer.text) {
        fwrite(data,1,length,stderr);
        return;
    }
    memcpy(report_writer.text,data,length);
    report_writer.size=length;
    report_writer.pending=true;
    LightEvent_Signal(&report_writer.work);
}
