/* From ctr/present: gcc -Itests -Wall -O2 tests/pacing.c -o /tmp/pacing
 * Tests the device branches against independently timed LCD and DSP mocks. */
#define __3DS__ 1
#define CTR_NO_VOICES 1  /* test_voices.c runs the real callback */
#include "../present.c"

int ctr_collect = 1, ctr_netlaunch, ctr_late_skip, eidos3ds_wide = 1;
unsigned ctr_lcd_possible,ctr_lcd_bands;
unsigned ctr_stereo_style, eidos3ds_depth = 100;
unsigned ctr_history_frames, ctr_retry_frames, ctr_encounter_frames;
static unsigned calls[METRIC_COUNT], mixed, top_at, gpu_at, eyes;
static unsigned attempts, blocking, finished;
static bool lower_busy;
static unsigned prefetches, cost;
static u8 top[256*192*4], bottom[sizeof(top)], l[320*192*4], r[sizeof(l)];

unsigned long long ctr_stamp(void) { return 1; }
void ctr_prefetch_idle(void) { ++prefetches; now+=cost; }
void ctr_record(int part, unsigned long long start) { assert(start); ++calls[part]; }
void ctr_event(const char *s, unsigned id, unsigned n) { abort(); }
void ctr_stats(unsigned f, unsigned shown, unsigned ms, unsigned depth) { abort(); }
unsigned bw_io_read32(unsigned a) { abort(); }
unsigned short bw_io_read16(unsigned a) { abort(); }
int ctr_encounter_view(const u8 *src, const u8 **left, const u8 **right) { return 0; }

static void check_target(void *left, void *right)
{
    assert(!gspIsPresentPending(GSP_SCREEN_TOP));
    assert(gspIsPresentPending(GSP_SCREEN_BOTTOM)==lower_busy);
    assert(left == frame_left && right == (eyes==2 ? frame_right : NULL));
    assert(stereo == (eyes==2) && !in_flight);
}

int pica_try_lcd_field(void *left, void *right)
{
    check_target(left,right);
    ++attempts;
    return in_flight = mixed >= gpu_at;
}

int pica_lcd_field(void *left, void *right)
{
    check_target(left,right);
    ++blocking;
    return in_flight = true;
}

int gx_lcd_submit(const u8 *src, const u8 *right, unsigned w, void *left, void *dest)
{
    assert(!src && !right && w==256);
    check_target(left,dest);
    return in_flight = true;
}

void gx_lcd_settle(void) {}
int gx_lcd_present(int stereo) { (void)stereo; return 0; }
unsigned long long gx_lcd_flipped(void) { return 0; }
void gx_lcd_finish(void)
{
    assert(in_flight && !pending);
    in_flight=false;
    ++finished;
}

static void mix(short *samples, unsigned frames)
{
    assert(frames==CHUNK);
    samples[0]=(short)queue_count;
    if (++mixed==top_at) pending &= ~(1u<<GSP_SCREEN_TOP);
}

static void bind_checks(void)
{
    unsigned cases=0;
    for (unsigned views=0;views<4;++views)
    for (unsigned mask=0;mask<256;++mask) {
        pending=mask&3;
        eidos3ds_depth=mask&4;
        diag.enabled=diag.due=!!(mask&8);
        gx_enabled=!!(mask&16);
        lcd_queued=!!(mask&32);
        retry_views=!!(mask&64);
        diag.wide=!!(mask&128);
        void *left=NULL,*right=NULL;
        bool eligible=CTR_PRISM_ACTIVE && !(mask&(1|8|32|64)) && (mask&16) &&
                      (views==1 || (views==2 && (mask&4)));
        assert(!!ctr_prism_buffers(views,&left,&right)==eligible);
        assert(left==(eligible ? frame_left : NULL));
        assert(right==(eligible && views==2 ? frame_right : NULL));
        assert(pending==(mask&3) && !waits[0] && !waits[1]);
        ++cases;
    }
    diag.enabled=diag.due=diag.wide=lcd_queued=false;
    retry_views=pending=0;
    eidos3ds_depth=100;
    printf("%u direct buffer acquisition schedules passed\n",cases);
}

int main(void)
{
    CtrInput pad;
    diag.checked=true;
    now=1;
    assert(ctr_present_poll(&pad) && !prefetches);
    const unsigned ms=SYSCLOCK_ARM11/1000;
    now=1+FRAME_TICKS-2*ms;
    assert(ctr_present_poll(&pad) && !prefetches);
    now=1+2*FRAME_TICKS-5*ms;
    cost=2*ms;
    assert(ctr_present_poll(&pad) && prefetches==1 && now==1+2*FRAME_TICKS-3*ms);
    diag.half_rate=true;
    now=1+3*FRAME_TICKS-5*ms;
    assert(ctr_present_poll(&pad) && prefetches==2 && now==1+3*FRAME_TICKS);
    now=1+4*FRAME_TICKS-5*ms;
    cost=8*ms;
    assert(ctr_present_poll(&pad) && prefetches==3 && now==1+4*FRAME_TICKS+3*ms);
    now=1+2*FRAME_TICKS;
    assert(ctr_present_poll(&pad) && prefetches==3 && now==1+2*FRAME_TICKS);
    bind_checks();
    gx_enabled=1;
    assert(ctr_present_audio(mix,32768) && queue_count==COUNT);
    unsigned cases=0, successes=0, last_chance=0, overlapped=0;
    for (eyes=1;eyes<=2;++eyes)
    for (unsigned n=0;n<=COUNT;++n)
    for (top_at=0;top_at<=3;++top_at)
    for (gpu_at=0;gpu_at<=3;++gpu_at)
    for (unsigned b=0;b<=1;++b) {
        lower_busy=b;
        pending=2*b+(top_at>0);
        mixed=attempts=blocking=finished=calls[METRIC_RETRY]=0;
        waits[0]=waits[1]=0;
        for (unsigned i=0;i<n;++i)
            waves[(queue_count+i)%COUNT].status=NDSP_WBUF_DONE;
        ctr_present_queue_view(eyes);
        assert(ctr_present_audio(mix,32768));
        assert(mixed==n && !waits[0] && !waits[1]);
        unsigned ready = top_at>gpu_at ? top_at : gpu_at;
        unsigned limit = n==0 ? 0 : n>2 ? 2 : n-1;
        bool early = ready<=limit;
        assert(lcd_queued==early && in_flight==early);
        assert(calls[METRIC_RETRY]==(early ? ready : limit));
        assert(attempts<=3);
        successes += early && ready;
        assert(ctr_retry_frames==successes);
        unsigned queued=calls[METRIC_QUEUE];
        ctr_present_draw(top,bottom,l,eyes==2 ? r : NULL);
        assert(calls[METRIC_QUEUE]==queued);
        assert(!retry_views && !lcd_queued && !in_flight);
        bool ready_now=CTR_PRISM_ACTIVE && ready<=n;
        last_chance+=ready_now && !early;
        overlapped+=!early && !ready_now && !b;
        assert(blocking==!(early || ready_now) && finished==1 && pending==3);
        assert(attempts<=4);
        assert(waits[0]==(top_at>n) && waits[1]==b);
        ++cases;
    }
    if (CTR_PRISM_ACTIVE) assert(last_chance && overlapped);
    printf("%u last-chance transfers, %u early lower updates eligible\n",last_chance,overlapped);
    /* History can also start with a lower swap outstanding. A pending
     * top swap or a diagnostic screenshot must suppress that shortcut. */
    eyes=1;
    assert(!ctr_present_queue_history());
    pending=2;
    diag.due=true;
    assert(!ctr_present_queue_history());
    diag.due=false;
    assert(ctr_present_queue_history() && ctr_history_frames==1);
    ctr_present_draw(top,bottom,NULL,NULL);
    assert(!in_flight && !lcd_queued && pending==3);
    printf("%u schedules passed, %u extra early submissions, history passed\n",cases,successes);
    return 0;
}
