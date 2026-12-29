#include "cellGcmSys.h"
#include "vm.h"
#include "ppu_memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

extern void cellGcm_rsx_process_fifo(void);
extern void (*g_gcm_label_write_hook)(void);
#ifdef R1_NATIVE_CE_HOST
extern int r1_native_host_check(u32 base);
#endif

enum { io_base = 0x1000000, start = 0x4000, label_offset = 0x410 };
static u32 control, label, before, expected, value, method;
static unsigned writes, faults, failures;
static DWORD original;

/* CE's hook runs after the store. Trap only the test label's write to
 * distinguish GET-before-label from GET-between-label-and-hook. */
static LONG CALLBACK observe_store(EXCEPTION_POINTERS* info)
{
    const EXCEPTION_RECORD* e = info->ExceptionRecord;
    if (e->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || e->NumberParameters < 2 ||
        e->ExceptionInformation[0] != 1 ||
        e->ExceptionInformation[1] != (ULONG_PTR)(vm_base + label))
        return EXCEPTION_CONTINUE_SEARCH;
    before = vm_read32(control + 4);
    ++faults;
    DWORD ignored;
    if (!VirtualProtect(vm_base + label, 4, original, &ignored))
        return EXCEPTION_CONTINUE_SEARCH;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void released(void)
{
    const u32 after = vm_read32(control + 4), actual = vm_read32(label);
    printf("%04x release %u GET before=%08x hook=%08x expected=%08x label=%08x\n",
           method, writes + 1, before, after, expected, actual);
    ++writes;
    if (faults != writes || before != expected || after != expected || actual != value)
        ++failures;
    expected += 4;
    value = 0x55667788;
    if (method == 0x1d70) value = 0x55887766;
    if (writes == 1 && !VirtualProtect(vm_base + label, 4, PAGE_READONLY, &original))
        ++failures;
}

static void check(u32 offset_method, u32 release, u32 begin, unsigned count)
{
    const u32 words[] = {
        0x40000 | offset_method, label_offset,
        0x40000000 | (count << 18) | release, 0x11223344, 0x55667788
    };
    u32 put = begin;
    for (unsigned i = 0; i < 3 + count; ++i, put += 4)
        vm_write32(io_base + put, words[i]);
    vm_write32(io_base + put, 0); /* trailing NOP: final GET differs from both releases */
    put += 4;
    vm_write32(label, 0);
    method = release;
    value = release == 0x1d70 ? 0x11443322 : 0x11223344;
    expected = begin + 16;
    writes = faults = 0;
    if (vm_read32(control + 4) != begin ||
        !VirtualProtect(vm_base + label, 4, PAGE_READONLY, &original)) {
        ++failures;
        return;
    }
    vm_write32(control, put);
    cellGcm_rsx_process_fifo();
    DWORD ignored;
    if (!VirtualProtect(vm_base + label, 4, original, &ignored)) exit(3);
    const u32 final = vm_read32(control + 4);
    printf("%04x count=%u final GET=%08x expected=%08x\n", release, count, final, put);
    if (writes != count || faults != count || final != put) ++failures;
}

int main(void)
{
    if (_putenv_s("GCM_GET_EQ_PUT", "0") || vm_init() != CELL_OK ||
        vm_commit(VM_HLE_INJECT_BASE, VM_HLE_INJECT_SIZE) != CELL_OK ||
        vm_commit(0xc0000000u, 0x100000) != CELL_OK ||
        cellGcm_syscall_bringup(0x100000) != 0xc0000000u) return 2;
    cellGcm_syscall_iomap(io_base, 0, 0x100000);
#ifdef R1_NATIVE_CE_HOST
    if (!r1_native_host_check(io_base)) return 4;
#endif
    cellGcm_syscall_set_fifo(start, start);
    control = cellGcm_control_guest_addr();
    label = VM_HLE_INJECT_BASE + label_offset;
    void* handler = AddVectoredExceptionHandler(1, observe_store);
    if (!handler) return 3;
    g_gcm_label_write_hook = released;
    u32 begin = start;
    for (unsigned count = 1; count <= 2; ++count) {
        const u32 stride = (4 + count) * 4;
        check(0x64, 0x6c, begin, count);
        check(0x1d6c, 0x1d70, begin + stride, count);
        check(0x1d6c, 0x1d74, begin + 2 * stride, count);
        begin += 3 * stride;
    }
    g_gcm_label_write_hook = NULL;
    RemoveVectoredExceptionHandler(handler);
    vm_shutdown();
    printf("R1 native GET failures=%u\n", failures);
    return failures != 0;
}
