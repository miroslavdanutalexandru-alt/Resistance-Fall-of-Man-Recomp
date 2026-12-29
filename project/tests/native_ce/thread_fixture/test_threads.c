#include "sys_ppu_thread.h"
#include "../handoff_fixture/ppu_epoch.h"
#include <stdio.h>

uint8_t* vm_base;
uint32_t ppu_vm_size = 0x100000;
uint32_t g_ppu_main_stack_top = 0x90000000;
void ppu_resv_register(ppu_context* ctx) { (void)ctx; }
int ps3_intr_is_handler(unsigned long long tid) { (void)tid; return 0; }
int ps3_intr_wait(unsigned long long tid) { (void)tid; return 0; }
uint32_t vm_read32(uint64_t addr) { (void)addr; return 0; }
extern unsigned long ppu_host_tid_by_name(const char*);
extern unsigned ppu_thread_prof_pc(unsigned);
extern void ppu_prof_stamp(void*, unsigned);

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL: %s\n", #expr); return 1; } } while (0)
static HANDLE resume;
static void worker(ppu_context* ctx)
{
    ppu_prof_stamp(ctx, 0x1234);
    ppu_thread_note_block(ctx->thread_id);
    WaitForSingleObject(resume, INFINITE);
    ctx->gpr[3] = 0x5678;
    sys_ppu_thread_exit(ctx);
}

int main(void)
{
    lv2_syscall_table table;
    uint64_t epoch = r1_ppu_begin();
    CHECK(epoch);
    sys_ppu_thread_init(&table);
    CHECK(table.handlers[42] == sys_ppu_thread_exit);
    vm_base = VirtualAlloc(NULL, ppu_vm_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    CHECK(vm_base);
    g_vm_stack_alloc.next_addr = 0x10000;
    g_vm_stack_alloc.region_end = ppu_vm_size;
    g_ppu_thread_entry_trampoline = worker;
    resume = CreateEventA(NULL, FALSE, FALSE, NULL);
    CHECK(resume);
    ppu_context main_ctx = {0};
    main_ctx.thread_id = ppu_thread_register_main_priority(1000);
    main_ctx.gpr[3] = 0x200;
    CHECK(sys_ppu_thread_get_stack_information(&main_ctx) == CELL_OK);
    CHECK(__builtin_bswap32(*(uint32_t*)(vm_base + 0x200)) == g_ppu_main_stack_top - VM_PPU_STACK_SIZE);
    memcpy(vm_base + 0x300, "AudioDisplayPS3", sizeof("AudioDisplayPS3"));
    for (int pass = 0; pass < 4; ++pass) {
        main_ctx.gpr[3] = 0x100;
        main_ctx.gpr[4] = 0x10000;
        main_ctx.gpr[6] = 50;
        main_ctx.gpr[7] = 0x4000;
        main_ctx.gpr[8] = pass != 2;
        main_ctx.gpr[9] = 0x300;
        CHECK(table.handlers[41] == sys_ppu_thread_create);
        CHECK(table.handlers[41](&main_ctx) == CELL_OK);
        unsigned tid = (unsigned)__builtin_bswap64(*(uint64_t*)(vm_base + 0x100));
        CHECK(ppu_thread_exists(tid) && ppu_thread_priority(tid) == 50);
        ppu_thread_info* t = &g_ppu_threads[tid - 1];
        CHECK(t->blocked && ppu_thread_prof_pc(tid) == 0x1234);
        CHECK(ppu_host_tid_by_name("Audio") == t->host_tid);
        CHECK(GetThreadPriority(t->host_thread) == THREAD_PRIORITY_HIGHEST);
        CHECK(t->stack_addr && vm_base[t->stack_addr] == 0);
        vm_base[t->stack_addr] = 1;
        main_ctx.gpr[3] = tid;
        main_ctx.gpr[4] = 0x400;
        if (pass < 2) {
            if (pass == 0) {
                HANDLE host = t->host_thread, done = t->finish_event;
                const uint32_t stack = t->stack_addr;
                t->joining = 1;
                CHECK(sys_ppu_thread_detach(&main_ctx) == (int32_t)CELL_EBUSY);
                t->joining = 0;
                t->state = PPU_THREAD_STATE_FINISHED;
                t->proc_out = 1;
                CHECK(sys_ppu_thread_detach(&main_ctx) == (int32_t)CELL_EBUSY);
                CHECK(t->joinable && t->state == PPU_THREAD_STATE_FINISHED);
                t->proc_out = 0;
                t->state = PPU_THREAD_STATE_RUNNING;
                CHECK(SetEvent(done));
                CHECK(sys_ppu_thread_join(&main_ctx) == (int32_t)CELL_EBUSY);
                CHECK(ppu_thread_exists(tid) && !t->joining && t->stack_addr == stack);
                CHECK(t->host_thread == host && t->finish_event == done);
                CHECK(WaitForSingleObject(host, 0) == WAIT_TIMEOUT);
                CHECK(*(uint64_t*)(vm_base + 0x400) == 0);
            }
            SetEvent(resume);
            CHECK(sys_ppu_thread_join(&main_ctx) == CELL_OK);
            CHECK(__builtin_bswap64(*(uint64_t*)(vm_base + 0x400)) == 0x5678);
        } else {
            if (pass == 2) CHECK(sys_ppu_thread_join(&main_ctx) == (int32_t)CELL_EINVAL);
            HANDLE worker_handle = OpenThread(SYNCHRONIZE, FALSE, t->host_tid);
            CHECK(worker_handle);
            CHECK(r1_ppu_stop(epoch));
            if (pass == 3) {
                CHECK(sys_ppu_thread_join(&main_ctx) == (int32_t)CELL_EBUSY);
                CHECK(!t->joining && sys_ppu_thread_detach(&main_ctx) == CELL_OK);
            }
            CHECK(!r1_ppu_drain(epoch, 10) && !r1_ppu_begin());
            *(uint64_t*)(vm_base + 0x100) = 0;
            main_ctx.gpr[3] = 0x100;
            main_ctx.gpr[4] = 0x10000;
            CHECK(sys_ppu_thread_create(&main_ctx) == (int32_t)CELL_EAGAIN);
            CHECK(*(uint64_t*)(vm_base + 0x100) == 0);
            SetEvent(resume);
            CHECK(r1_ppu_drain(epoch, 2000));
            CHECK(WaitForSingleObject(worker_handle, 2000) == WAIT_OBJECT_0);
            CloseHandle(worker_handle);
            if (pass == 2) {
                uint64_t old = epoch;
                epoch = r1_ppu_begin();
                CHECK(epoch && epoch != old && !r1_ppu_stop(old));
            }
        }
        CHECK(!ppu_thread_exists(tid) && !ppu_host_tid_by_name("Audio"));
    }
    uint64_t next = r1_ppu_begin();
    CHECK(next && next != epoch && !r1_ppu_stop(epoch));
    CHECK(r1_ppu_stop(next) && r1_ppu_drain(next, 0));
    CloseHandle(resume);
    VirtualFree(vm_base, 0, MEM_RELEASE);
    return 0;
}
