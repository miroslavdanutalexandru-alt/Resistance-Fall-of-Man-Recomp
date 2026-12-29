#include "ce_packets.h"
#include <string.h>

uint32_t g_rsx_engine_frame;
static rsx_dispatch reference, trial;
static struct { u32 method, first, count, reg; } events[2][2047];
static u32 lengths[2];

static void record(const rsx_dispatch* r, u32 m, u32 first, u32 count)
{
    const unsigned side = r == &trial, i = lengths[side]++;
    events[side][i].method = m;
    events[side][i].first = first;
    events[side][i].count = count;
    events[side][i].reg = r->regs[m >> 2];
}
static void arrays(void* u, const rsx_dispatch* r, u32 first, u32 count)
{ record(r, 0x1814, first, count); }
static void indices(void* u, const rsx_dispatch* r, u32 first, u32 count)
{ record(r, 0x1824, first, count); }

int main(void)
{
    rsx_dispatch_sink sink = {0};
    sink.draw_arrays = arrays;
    sink.draw_index_array = indices;
    rsx_dispatch_init(&reference, &sink);
    rsx_dispatch_init(&trial, &sink);
    u8 bytes[2047 * 4 + 1];
    u8* p = bytes + 1;
    for (unsigned i = 0; i < 2047 * 4; ++i) p[i] = (u8)(i * 71 + i / 4);
    memset(p, 0, 4);
    memset(p + 4, 255, 4);
    if (r1_ce_batches(&trial, 0x1824, 0, 2, p, 1, 0) ||
        r1_ce_batches(&trial, 0x1814, 0, 2, p, 0, 1) ||
        r1_ce_batches(&trial, 0x1824, 4, 2, p, 1, 1) ||
        r1_ce_batches(&trial, 0x3824, 0, 2, p, 1, 1) ||
        r1_ce_batches(&trial, 0x1824, 0, 2048, p, 1, 1) ||
        memcmp(&reference, &trial, sizeof trial) || lengths[1]) return 1;
    for (u32 m = 0x1814; m <= 0x1824; m += 16) {
        lengths[0] = lengths[1] = 0;
        for (u32 i = 0; i < 2047; ++i) {
            u32 v;
            memcpy(&v, p + 4*i, sizeof v);
            rsx_dispatch_method(&reference, m, __builtin_bswap32(v));
        }
        if (!r1_ce_batches(&trial, m, 0, 2047, p, 1, 1) ||
            lengths[0] != 2047 || lengths[1] != lengths[0] ||
            memcmp(events[0], events[1], sizeof events[0]) ||
            memcmp(&reference, &trial, sizeof trial)) return 2;
    }
    reference.inline_len = trial.inline_len = 4;
    if (r1_ce_batches(&trial, 0x1818, 0, 2, p, 0, 1) ||
        r1_ce_batches(&trial, 0x1818, 4, 2, p, 1, 0) ||
        r1_ce_batches(&trial, 0x1818, 0, 1, p, 1, 0) ||
        r1_ce_batches(&trial, 0x3818, 0, 2, p, 1, 0) ||
        memcmp(&reference, &trial, sizeof trial)) return 3;
    for (u32 pass = 0; pass < 3; ++pass) {
        const u32 n = pass ? 3 : 2047;
        if (pass) reference.inline_len = trial.inline_len =
            RSX_DSP_INLINE_MAX_BYTES - (pass == 1 ? 12 : 4);
        const int handled = r1_ce_batches(&trial, 0x1818, 0, n, p, 1, 0);
        if (handled != (pass != 2) || (!handled && memcmp(&reference, &trial, sizeof trial)))
            return 4;
        for (u32 i = 0; i < n; ++i) {
            u32 v;
            memcpy(&v, p + 4*i, sizeof v);
            rsx_dispatch_method(&reference, 0x1818, __builtin_bswap32(v));
            if (!handled) rsx_dispatch_method(&trial, 0x1818, __builtin_bswap32(v));
        }
        if (memcmp(&reference, &trial, sizeof trial)) return 5;
    }
    return 0;
}
