#pragma once
#include "r1_continuation.h"
#include <stdio.h>

enum { R1_SLICE_LIMIT = 4096, R1_SLICE_VERSION = 1 };
typedef struct {
    uint32_t version, stride, count, window;
} R1SliceHeader;

/* Local diagnostic format; never persist guest pointers or the render target. */
typedef struct {
    R1Observation event;
    uint32_t primitive, count, post_gen, post_seq, parity, staged;
    uint32_t open, seq, epoch, barrier, fp, table_ok, parity_ok, last_record;
    uint32_t ib_end, cursor, capacity, lo, hi, post_lo, post_hi;
    uint32_t base, used, limit, attributes;
    uint64_t offset[16];
    uint32_t stride[16], size[16], local[16];
    uint32_t bytes, decoded, restart_hit;
    uint8_t input[1024];
} R1Slice;

static inline int r1_slice_write(FILE* f, const R1Slice* slices, unsigned count, unsigned window)
{
    const R1SliceHeader header = {R1_SLICE_VERSION, sizeof(R1Slice), count, window};
    return f && count && count <= R1_SLICE_LIMIT &&
           fwrite(&header, sizeof header, 1, f) == 1 &&
           fwrite(slices, sizeof *slices, count, f) == count;
}

static inline int r1_slice_guard(const R1Slice* s)
{
    const R1DrawKey* k = &s->event.draw.key;
    return s->open && s->event.draw.valid && s->ib_end == s->cursor &&
           s->cursor <= s->capacity && s->count <= s->capacity - s->cursor &&
           k->epoch == s->epoch && k->barrier == s->barrier && k->fp == s->fp &&
           s->table_ok && s->parity_ok && s->last_record;
}

static inline int r1_slice_range(const R1Slice* s, uint32_t lo, uint32_t hi)
{
    if ((uint64_t)hi + s->base > 0xfffff || s->attributes > 16 || lo > hi) return 0;
    uint64_t need = s->used;
    for (unsigned k = 0; k < s->attributes; ++k) {
        uint64_t start = s->offset[k] + ((uint64_t)lo + s->base) * s->stride[k];
        uint64_t end = s->offset[k] + ((uint64_t)hi + s->base) * s->stride[k] + s->size[k];
        if ((s->local[k] && end > 0x10000000ull) || end - start > (32u << 20)) return 0;
        need += end - start + 32;
    }
    return need <= s->limit;
}
