#include <stdint.h>
uint8_t* vm_base;
uint32_t ppu_vm_size;
#include "channels.inc"
#include "detached.h"
int r1_test_idle_worker(void);
int r1_close_pool(void);
void r1_free_retired_pool(void);

/* Windows links the unrelated policy paths too. No guest service may run. */
uint32_t g_ydkj_real_spurs_ea, g_ydkj_real_taskset_ea, g_ydkj_real_taskid;
uint32_t g_barrier_sync_watch, g_spu_image_src_ea, g_spu_image_ls_start, g_spu_image_span;
unsigned long long ps3_ms_now(void) { return GetTickCount64(); }
void spurs_ef_set_from_spu(uint32_t ea, uint16_t bits) { abort(); }
void ydkj_wake_all_event_flags(void) { abort(); }
uint64_t spurs_pm_build_context(uint8_t* ls, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    abort();
}

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL: %s\n", #expr); return 1; } } while (0)
static spu_context reader, writer;
static HANDLE ready, proceed;
static void read_entry(spu_context* ctx)
{
    spu_rdch(ctx, SPU_RdInMbox);
    abort();
}
static void write_entry(spu_context* ctx)
{
    SetEvent(ready);
    WaitForSingleObject(proceed, INFINITE);
    spu_wrch(ctx, SPU_WrOutMbox, spu_splat_u32(7));
    abort();
}
static DWORD WINAPI worker(void* arg)
{
    return !spu_run_with_halt(arg == &reader ? read_entry : write_entry, arg);
}
static DWORD WINAPI stalled(void* arg)
{
    WaitForSingleObject(arg, INFINITE);
    return 0;
}
int main(void)
{
    spu_context_init(&reader, 0);
    spu_context_init(&writer, 1);
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    proceed = CreateEventW(NULL, TRUE, FALSE, NULL);
    CHECK(ready && proceed);
    HANDLE a = CreateThread(NULL, 0, worker, &reader, 0, NULL);
    CHECK(a);
    ULONGLONG start = GetTickCount64();
    while (!__atomic_load_n(&reader.ch_waiting, __ATOMIC_SEQ_CST)) {
        CHECK(GetTickCount64() - start < 2000);
        Sleep(1);
    }
    HANDLE b = CreateThread(NULL, 0, worker, &writer, 0, NULL);
    CHECK(b && WaitForSingleObject(ready, 2000) == WAIT_OBJECT_0);
    CHECK(!r1_spu_stop_runs(30));
    CHECK(WaitForSingleObject(a, 300) == WAIT_OBJECT_0);
    CHECK(reader.status == SPU_STATUS_STOPPED && !reader.ch_waiting);
    CHECK(WaitForSingleObject(b, 0) == WAIT_TIMEOUT);
    CHECK(SetEvent(proceed) && r1_spu_stop_runs(2000));
    CHECK(WaitForSingleObject(b, 2000) == WAIT_OBJECT_0);
    CHECK(writer.status == SPU_STATUS_STOPPED && !writer.ch_out_mbox.count);
    CHECK(spu_run_with_halt(read_entry, &reader) == 1);
    CHECK(ResetEvent(proceed));
    CHECK(r1_test_idle_worker());
    CHECK(r1_spawn_detached(0, stalled, proceed, 0));
    CHECK(!r1_join_detached(0));
    CHECK(r1_close_detached() && r1_close_pool());
    CHECK(!r1_spawn_detached(0, stalled, proceed, 0));
    CHECK(!r1_join_detached(30));
    CHECK(SetEvent(proceed) && r1_join_detached(2000));
    r1_free_retired_pool();
    CloseHandle(a); CloseHandle(b); CloseHandle(ready); CloseHandle(proceed);
    return 0;
}
