/* A single update can load all four battle modules. Keep wireless
 * delivery immediate and submit one ordered SD write per burst. */
static char sprint_events[1024];
static size_t sprint_event_bytes;

void ctr_flush_load_events(void)
{
    if (!sprint_event_bytes) return;
    report_write(sprint_events,sprint_event_bytes);
    sprint_event_bytes=0;
}

static int sprint_load_event(const char *stage,unsigned frame,const char *line)
{
    if (!CTR_SPRINT_ACTIVE || !report_writer.thread || ctr_report.active ||
        !frame || (strcmp(stage,"overlay load") && strcmp(stage,"overlay ready") &&
                   strcmp(stage,"battle active"))) return 0;
    size_t n=strlen(line);
    if (n>sizeof sprint_events) return 0;
    if (n>sizeof sprint_events-sprint_event_bytes) ctr_flush_load_events();
    memcpy(sprint_events+sprint_event_bytes,line,n);
    sprint_event_bytes+=n;
    stream_line(line);
    return 1;
}
