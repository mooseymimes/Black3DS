/* Compare driver snapshots and short-buffer behavior through the real
 * sequencer. Check both command formats against Summit's pool scan. */
#define main eidos_sound_tests
#include "test_snd.c"
#undef main
#include "snd.c"
#include <assert.h>
#include <time.h>

int ctr_bench_reference;
extern int ctr_snd_main_span(const void *,size_t);
enum { INFO_BYTES=0x11e0, BASE=0x0214bb00, RUNS=4096 };
static u8 expected[INFO_BYTES];
static u8 tiny[INFO_BYTES];
static unsigned custom_calls;

static void *custom(u64 value, size_t *avail)
{
    ++custom_calls;
    *avail=value;
    return tiny;
}

static void snapshot(u8 *info,u32 argument)
{
    for (int mode=1;mode>=0;--mode) {
        ctr_bench_reference=mode;
        memset(info,0xa5,INFO_BYTES);
        send1(BW_SND_CMD_READ_DRIVER_INFO,argument,0,0,0);
        if (mode) memcpy(expected,info,INFO_BYTES);
        else assert(memcmp(info,expected,INFO_BYTES)==0);
    }
}

static void check_pool(void)
{
    static BwSndCommandWire commands[512];
    unsigned probes=0;
    for (int mode=0;mode<3;++mode) {
        /* No dereference of the synthetic pointer crossing the 26-bit wrap. */
        u8 *base=mode==1 ? (u8 *)(uintptr_t)0x03fffe00 : (u8 *)commands;
        unsigned stride=(mode==2 ? 2 : 1)*sizeof(BwSndCommandWire);
        bw_arm7_snd_bind_pool(base,256,stride);
        for (int i=-2; i<(int)stride*256+2; ++i) {
            u32 data=((u32)(uintptr_t)base+i)&FIFO_DATA_MASK;
            ctr_bench_reference=1;
            BwSndCommandWire *old=find_list(data);
            ctr_bench_reference=0;
            assert(old==find_list(data));
            ++probes;
        }
    }
    printf("%u command lookups matched, including FIFO wrap and custom stride.\n",probes);
}

int main(void)
{
    static u8 objects[1024];
    check_pool();
    fresh();
    start_seq(2,k_basic,sizeof k_basic);
    u8 *info=ds_mem(BASE,2*INFO_BYTES);
    assert(ctr_snd_main_span(info,2*INFO_BYTES));
    u8 *last=ds_mem(BW_DS_MAIN_BASE+BW_DS_MAIN_SIZE-INFO_BYTES,INFO_BYTES);
    assert(ctr_snd_main_span(last,INFO_BYTES));
    assert(!ctr_snd_main_span(last+1,INFO_BYTES));
    assert(!ctr_snd_main_span(info,SIZE_MAX));
    assert(!ctr_snd_main_span(tiny,INFO_BYTES));
    for (unsigned i=0;i<sizeof objects;++i)
        bw_ds_register(0x01000000+4*i,&objects[i],1,"control-test");
    for (int i=0;i<256;++i) {
        run_driver_frames(1);
        unsigned offset=(i&1)*INFO_BYTES;
        snapshot(info+offset,i&2 ? BASE+offset : (u32)(uintptr_t)(info+offset));
        assert(bw_rd32(info+offset+0x11c0)==(u32)(uintptr_t)(info+offset));
    }
    snapshot(last,(u32)(uintptr_t)last);
    clock_t ms[2];
    for (int mode=1;mode>=0;--mode) {
        ctr_bench_reference=mode;
        clock_t start=clock();
        for (int i=0;i<RUNS;++i)
            send1(BW_SND_CMD_READ_DRIVER_INFO,BASE+(i&1)*INFO_BYTES,0,0,0);
        ms[mode]=clock()-start;
    }
    printf("%u driver snapshots, host CPU %.2f -> %.2f ms with 1024 extra objects.\n",
           RUNS,1000.0*ms[1]/CLOCKS_PER_SEC,1000.0*ms[0]/CLOCKS_PER_SEC);
    bw_ds_register(0x01010000,info+7,1,"control-alias");
    assert(!ctr_snd_main_span(info,INFO_BYTES));
    snapshot(info,BASE);
    assert(bw_ds_unregister(0x01010000));
    assert(!ctr_snd_main_span(info,INFO_BYTES));
    snapshot(info,BASE);
    bw_snd_set_resolver(custom);
    snapshot(tiny,INFO_BYTES-1);
    for (unsigned i=0;i<sizeof tiny;++i) assert(tiny[i]==0xa5);
    snapshot(tiny,INFO_BYTES);
    assert(custom_calls==4 && bw_rd32(tiny+0x11c0)==(u32)(uintptr_t)tiny);
    bw_snd_set_resolver(NULL);
    boot();
    assert(ctr_snd_main_span(ds_mem(BASE,INFO_BYTES),INFO_BYTES));
    printf("Driver snapshot bytes matched across 261 cases, including aliases, bounds and custom resolution.\n");
    return 0;
}
