/* gcc -std=c11 -O2 -Wall -Wextra -Werror ctr/present/tests/report_batch.c -o /tmp/report_batch */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint64_t u64;
#define SYSCLOCK_ARM11 268111856u
#define CTR_BENCHMARK 1
#define CTR_LEGACY_REPORT_CONTROL 1
static int ctr_bench_reference;
static u64 now;
static unsigned samples;
static u64 svcGetSystemTick(void) { ++samples; return now; }

typedef struct {
    char data[32768];
    size_t used;
    unsigned writes;
} Capture;
static Capture sd, socket_out, expected;
static unsigned immediate, blocks;

static void append(Capture *c,const char *p,size_t n)
{
    assert(n<=sizeof c->data-c->used);
    memcpy(c->data+c->used,p,n);
    c->used+=n;
    ++c->writes;
}

static int mock_fputs(const char *s,FILE *f)
{
    assert(f==stderr);
    ++immediate;
    append(&sd,s,strlen(s));
    now+=SYSCLOCK_ARM11/1000;
    return 0;
}

static size_t mock_fwrite(const void *p,size_t size,size_t n,FILE *f)
{
    assert(f==stderr && size==1 && n>0);
    ++blocks;
    append(&sd,p,n);
    now+=SYSCLOCK_ARM11/1000;
    return n;
}

static void stream_line(const char *s)
{
    append(&socket_out,s,strlen(s));
    now+=SYSCLOCK_ARM11/500;
}

#define fputs mock_fputs
#define fwrite mock_fwrite
#include "../../report_batch.inc"
#undef fwrite
#undef fputs

static void reset(void)
{
    assert(!ctr_report.active && !ctr_report.used);
    sd=(Capture){0};
    socket_out=(Capture){0};
    expected=(Capture){0};
    immediate=blocks=samples=0;
}

static void line(const char *s)
{
    append(&expected,s,strlen(s));
    ctr_report_line(s);
    assert(ctr_report.used<sizeof ctr_report.text);
}

static void check(size_t bytes,unsigned writes)
{
    assert(bytes<=expected.used);
    assert(sd.used==bytes && socket_out.used==bytes);
    assert(sd.writes==writes && socket_out.writes==writes);
    assert(!memcmp(sd.data,expected.data,bytes));
    assert(!memcmp(socket_out.data,expected.data,bytes));
}

static void report(int reference)
{
    enum { lines=24 };
    reset();
    ctr_bench_reference=reference;
    line("CTR event panic 24 1\n");
    check(expected.used,1);
    const size_t first=expected.used;
    const unsigned previous=ctr_report.last_us;
    ctr_report_begin();
    assert(ctr_report.active==!reference);
    for (unsigned i=0;i<lines;++i) {
        char buffer[128];
        snprintf(buffer,sizeof buffer,"CTR frame %u, %u of last 300 shown in %u ms\n",
                 300*(i+1),150+i,5000+i);
        line(buffer);
        if (reference) check(expected.used,i+2);
        else check(first,1);
    }
    now+=SYSCLOCK_ARM11/200; /* 5 ms of work before the final flush */
    ctr_report_end();
    assert(!ctr_report.active && !ctr_report.used);
    const unsigned writes=reference ? lines : 1;
    check(expected.used,1+writes);
    assert(samples==(reference ? 0u : 2u));
    assert(ctr_report.last_us==(reference ? previous : 8000u));
    ctr_report_end(); /* A second end must not resend the report. */
    line("CTR event panic 24 2\n");
    check(expected.used,2+writes);
    assert(blocks==!reference && immediate==(reference ? lines+2 : 2));
    printf("%s: %u report lines, %zu bytes, %u write%s per stream, both panic lines immediate.\n",
           reference ? "Reference" : "Batched",lines,expected.used-2*first,writes,writes==1?"":"s");
}

static void boundaries(void)
{
    reset();
    ctr_bench_reference=0;
    const size_t cap=sizeof ctr_report.text;
    char large[sizeof ctr_report.text+65];
    memset(large,'x',sizeof large);
    large[sizeof large-1]=0;
    ctr_report_begin();
    line("A");
    line(large+66); /* cap-2 bytes, leaving exactly one byte for NUL */
    check(0,0);
    assert(ctr_report.used==cap-1);
    line("B");
    check(cap-1,1);
    line(large+64); /* cap bytes bypass the buffer after flushing B */
    check(expected.used,3);
    line("prefix\n");
    line(large);
    check(expected.used,5);
    line("tail\n");
    ctr_report_end();
    check(expected.used,6);
    assert(blocks==4 && immediate==2 && !ctr_report.used);
    assert(ctr_report.last_us==18000 && samples==2);
    printf("Capacity %zu: exact fit, split, oversized bypass and tail preserved all %zu bytes in order.\n",
           cap,expected.used);
}

static void timing(void)
{
    reset();
    ctr_report_begin();
    now+=SYSCLOCK_ARM11/2000000;
    ctr_report_end();
    assert(ctr_report.last_us==0);
    ctr_report_begin();
    now+=SYSCLOCK_ARM11/2000000+1;
    ctr_report_end();
    assert(ctr_report.last_us==1);
    ctr_report_begin();
    now+=3601ull*SYSCLOCK_ARM11;
    ctr_report_end();
    assert(ctr_report.last_us==3600000000u && samples==6);
    check(0,0);
    puts("Clock includes SD and socket flushes (8000 us single, 18000 us split). Rounding, saturation and empty reports passed.");
}

int main(void)
{
    ctr_sd_log=1;
    report(1);
    report(0);
    boundaries();
    timing();
    return 0;
}
