#pragma once
#include "rsx_dispatch.h"
#include <string.h>

/* Called after CE's packet bounds, capture and method-class checks. */
static inline int r1_ce_batches(rsx_dispatch* r, u32 method, u32 step, u32 n,
                                const u8* be, int quick, int indexed)
{
    if (step || n < 2 || n > 2047 || !be) return 0;
    if (method == 0x1818 && quick) {
        const u32 bytes = n * 4;
        if (r->inline_len > RSX_DSP_INLINE_MAX_BYTES - bytes) return 0;
        /* CE stores the original BE stream. Read the register from the copy,
         * not from FIFO memory which may already have been rewritten. */
        memcpy(r->inline_data + r->inline_len, be, bytes);
        r->inline_len += bytes;
        u32 last;
        memcpy(&last, r->inline_data + r->inline_len - 4, 4);
        r->regs[method >> 2] = __builtin_bswap32(last);
        return 1;
    }
    void (*draw)(void*, const rsx_dispatch*, u32, u32);
    if (method == 0x1824 && indexed) draw = r->sink.draw_index_array;
    else if (method == 0x1814 && quick) draw = r->sink.draw_arrays;
    else return 0;
    if (!draw) return 0;
    for (u32 i = 0; i < n; ++i, be += 4) {
        const u32 first = ((u32)be[1] << 16) | ((u32)be[2] << 8) | be[3];
        r->regs[method >> 2] = ((u32)be[0] << 24) | first;
        draw(r->sink.user, r, first, (u32)be[0] + 1);
    }
    return 1;
}
