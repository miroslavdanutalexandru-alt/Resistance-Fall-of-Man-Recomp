#pragma once
#include "../../runtime/ppu/ppu_memory.h"

/* NV3089 moves guest bytes verbatim, with reservation bookkeeping per row. */
static inline void gcm_row_copy(uint32_t d, uint32_t s, uint32_t n)
{
    if (!n) return;
    const int reserved = vm_block_reserved(d, n);
    if (reserved) spu_lockline_lock();
    R1_CE_WRITE_BEGIN();
    memmove(vm_base + d, vm_base + s, n);
    R1_CE_WRITE_END();
    if (reserved) {
        vm_block_notify(d, n);
        spu_lockline_unlock();
    }
}
