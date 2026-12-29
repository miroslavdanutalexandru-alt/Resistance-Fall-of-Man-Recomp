#include <stdint.h>
#include <stdio.h>
#include "cellGcmSys.h"
#include "ppu_memory.h"
#include "spu_context.h"
#include "spu_coherency.h"

/* The offline host owns the arena initialized by R1's vm_init. */
uint8_t* vm_base;

/* No lifted PPU functions or main thread in the offline link test. */
uint32_t g_ppu_main_stack_top;
const struct lv2_bt_fentry { uint64_t addr; void* func; const char* name; } function_table[1] = {0};
const uint64_t function_table_count = 0;

extern void hle_gcm_callback(ppu_context* ctx);
extern void cellGcm_rsx_process_fifo(void);
extern void (*g_gcm_fifo_kick_hook)(void);

int r1_native_host_check(uint32_t base)
{
    static spu_context spu;
    ppu_context ppu = {0};
    const uint32_t ctx = base + 0x1000, ring = base + 0x8000;
    vm_write32(ctx, ring);
    vm_write32(ctx + 4, ring + 256);
    vm_write32(ctx + 8, ring + 4);
    cellGcm_syscall_set_fifo(0x8004, 0x8004);
    ppu.gpr[3] = ctx;
    ppu.gpr[4] = 65;
    hle_gcm_callback(&ppu);
    if (ppu.gpr[3] != (uint32_t)CELL_GCM_ERROR_INVALID_VALUE || vm_read32(ctx + 8) != ring + 4)
        return 0;

    spu.resv_ea = ring;
    spu.resv_valid = 1;
    spu_coh_reserve(&spu, ring);
    g_gcm_fifo_kick_hook = cellGcm_rsx_process_fifo;
    ppu.gpr[3] = ctx;
    ppu.gpr[4] = 64;
    hle_gcm_callback(&ppu);
    g_gcm_fifo_kick_hook = NULL;
    spu_coh_unregister(&spu);
    if (ppu.gpr[3] != CELL_OK || vm_read32(ctx + 8) != ring ||
        vm_read32(ring + 4) != 0x20008000 || spu.resv_valid) return 0;
    puts("R1 reservation: oversize rejected, exact fit recycled, SPU reservation invalidated");
    return 1;
}
