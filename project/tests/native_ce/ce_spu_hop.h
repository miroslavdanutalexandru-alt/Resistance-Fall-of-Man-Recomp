#pragma once

#include <stdint.h>
typedef struct { uint32_t cmd, lsa, ea, size; } spu_dma_trace_ent;
void spu_phys_trace_dump(const char* path);

/* R1's grouped lifts also emit an inline direct-hop path. Route both forms
 * through CE's drain so the pending target and IRQ checks share one owner. */
#define spu_hop_direct_ok(ctx, target) 0
#define SPU_HOP(ctx, target, fn) do { \
    (ctx)->pc = (target);             \
    SPU_TRAMPOLINE_FN(ctx) = (fn);    \
    return;                           \
} while (0)
