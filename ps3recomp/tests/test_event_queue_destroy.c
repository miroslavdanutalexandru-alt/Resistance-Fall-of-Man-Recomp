/* sys_event_queue_destroy with a thread blocked in sys_event_queue_receive on that queue (upstream #794): the waiter
 * is released with CELL_ECANCELED, destroy returns only after it has left the queue, and the slot can be created
 * again. It used to delete the queue's lock under the sleeping waiter, which then never woke (or crashed). Includes
 * the real implementation; everything it calls outside sys_event.c is a stub here. */
#include "../runtime/syscalls/sys_event.c"
#include <assert.h>

uint8_t* vm_base;
void ydkj_release_pending_threads(void) {}
int spu_dispatch_frame_by_queue(uint32_t q, uint32_t d) { (void)q; (void)d; return 0; }
void ppu_dump_guest_stack(ppu_context* c, const char* t) { (void)c; (void)t; }
uint32_t g_spu_pending_evt[3];
int      g_spu_pending_evt_valid;
size_t spu_elf_image_size(const uint8_t* i, size_t m) { (void)i; (void)m; return 0; }
int spu_workload_dispatch_async(const uint8_t* i, uint32_t s, uint32_t a) { (void)i; (void)s; (void)a; return -1; }
int64_t lv2_usec_deadline(uint64_t u) { LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); return q.QuadPart + (int64_t)(u * (uint64_t)f.QuadPart / 1000000u); }
int lv2_deadline_passed(int64_t d) { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart >= d; }

static int g_fails;
#define EXPECT_EQ(got, want) do { long long g_ = (got), w_ = (want); if (g_ != w_) { g_fails++; \
    fprintf(stderr, "FAIL line %d: %s = %lld, want %lld\n", __LINE__, #got, g_, w_); } } while (0)

static volatile LONG64 g_recv_rc = 1;
static DWORD WINAPI receiver(LPVOID p)
{
    ppu_context ctx; memset(&ctx, 0, sizeof(ctx));
    ctx.gpr[3] = (uint64_t)(uintptr_t)p;   /* queue id */
    ctx.gpr[4] = 0;                        /* no event buffer */
    ctx.gpr[5] = 0;                        /* wait forever */
    InterlockedExchange64(&g_recv_rc, sys_event_queue_receive(&ctx));
    return 0;
}

int main(void)
{
    vm_base = calloc(1, 0x10000); assert(vm_base);
    const uint32_t id = sys_event_queue_create_direct(0x1234, 8);
    EXPECT_EQ(id != 0, 1);
    EXPECT_EQ(sys_event_find_queue_by_key(0x1234), id);

    HANDLE h = CreateThread(NULL, 0, receiver, (LPVOID)(uintptr_t)id, 0, NULL);
    Sleep(100);                                       /* let it block in the receive */
    EXPECT_EQ(WaitForSingleObject(h, 0), WAIT_TIMEOUT);

    ppu_context ctx; memset(&ctx, 0, sizeof(ctx));
    ctx.gpr[3] = id;
    EXPECT_EQ(sys_event_queue_destroy(&ctx), CELL_OK);
    EXPECT_EQ(WaitForSingleObject(h, 2000), WAIT_OBJECT_0);
    EXPECT_EQ(g_recv_rc, (int64_t)(int32_t)CELL_ECANCELED);
    EXPECT_EQ(s_evt_queue_pins[id - 1], 0);
    EXPECT_EQ(s_evt_queue_retiring[id - 1], 0);
    EXPECT_EQ(sys_event_find_queue_by_key(0x1234), 0);
    EXPECT_EQ(sys_event_queue_push_by_id(id, 1, 2, 3, 4), -1);   /* gone */
    CloseHandle(h);

    /* the slot is free again and works */
    const uint32_t id2 = sys_event_queue_create_direct(0x5678, 8);
    EXPECT_EQ(id2, id);
    EXPECT_EQ(sys_event_queue_push_by_id(id2, 1, 2, 3, 4), 0);
    EXPECT_EQ(sys_event_queue_push_periodic_by_id(id2, 1, 2, 3, 4), 0);
    EXPECT_EQ(g_sys_event_queues[id2 - 1].count, 2);

    free(vm_base);
    if (g_fails) { fprintf(stderr, "%d check(s) failed\n", g_fails); return 1; }
    puts("PASS: destroying an event queue releases its blocked receiver with ECANCELED and frees the slot");
    return 0;
}
