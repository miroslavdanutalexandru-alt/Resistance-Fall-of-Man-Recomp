#include "sys_timer.h"
#include <intrin.h>

static uint64_t memory[3];
uint8_t* vm_base = (uint8_t*)memory;
uint32_t g_rsx_engine_frame;
static unsigned blocks;
static int fixed = 1;

int port_bench_fixed_clock(void) { return fixed; }
unsigned long long port_bench_elapsed_usec(void) { return 1234567; }
unsigned long long ps3_qpc_us(void) { return 0; }
void ppu_log_host_chain(const char* tag) { (void)tag; }
void ppu_thread_note_block(uint64_t tid) { if (tid == 42) ++blocks; }
int sys_event_queue_push_periodic_by_id(uint32_t id, uint64_t source, uint64_t a,
                                       uint64_t b, uint64_t* next, uint64_t period)
{
    return -1;
}

static DWORD WINAPI delayed_exit(void* release)
{
    return WaitForSingleObject(release, 3000);
}

int main(void)
{
    ppu_context ctx = {0};
    ctx.thread_id = 42;
    ctx.gpr[3] = 8;
    ctx.gpr[4] = 16;
    if (sys_time_get_current_time(&ctx) || _byteswap_uint64(memory[1]) != 1001 ||
        _byteswap_uint64(memory[2]) != 234567000) return 1;

    fixed = 0;
    LARGE_INTEGER before, after, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&before);
    if (sys_time_get_current_time(&ctx)) return 2;
    QueryPerformanceCounter(&after);
    uint64_t sec = _byteswap_uint64(memory[1]);
    if (sec < before.QuadPart / freq.QuadPart || sec > after.QuadPart / freq.QuadPart) return 3;

    uint64_t start = ppu_timebase_now();
    int64_t deadline = lv2_usec_deadline(1000);
    ctx.gpr[3] = 0;
    if (sys_timer_sleep(&ctx) || blocks != 1) return 4;
    ctx.gpr[3] = 3000;
    if (sys_timer_usleep(&ctx) || blocks != 2) return 5;
    if (!lv2_deadline_passed(deadline) || ppu_timebase_now() <= start) return 6;
    ctx.gpr[3] = 1;
    ctx.gpr[5] = 1000;
    sys_timer_info* t = &g_sys_timers[0];
    HANDLE release = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 0, delayed_exit, release, 0, NULL);
    if (!release || !stop || !thread) return 7;
    t->active = t->running = 1;
    t->stop_event = stop;
    t->thread_handle = thread;
    if (sys_timer_stop(&ctx) != (int32_t)CELL_EBUSY ||
        sys_timer_start(&ctx) != (int32_t)CELL_EBUSY ||
        sys_timer_destroy(&ctx) != (int32_t)CELL_EBUSY) return 8;
    if (!t->active || t->stop_event != stop || t->thread_handle != thread ||
        WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) return 9;
    SetEvent(release);
    if (WaitForSingleObject(thread, 2000) != WAIT_OBJECT_0 ||
        sys_timer_stop(&ctx) || t->thread_handle || t->stop_event ||
        sys_timer_destroy(&ctx) || t->active) return 10;
    CloseHandle(release);
    return 0;
}
