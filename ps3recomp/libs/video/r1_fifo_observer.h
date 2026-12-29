#pragma once
#include <stdint.h>

enum { R1_FIFO_CAPACITY = 64 };
enum { R1_VP_WORDS = 32 };
typedef struct { uint32_t count, words[R1_VP_WORDS]; } r1_vp_upload;
enum { R1_SURFACE_SETUP = (5u << 18) | 0x0200u };
typedef struct { uint32_t count, words[5]; } r1_surface_setup;

/* Last nonempty walk. Array index is the execution ordinal, not the IO address.
 * Even a contiguous trace says nothing about payload lifetime or GPU progress. */
typedef struct {
    uint64_t sequence;
    uint32_t begin, put, next, count;
    int gap, overflow;
    struct { uint32_t io, word, payload, second_payload, payload_valid, draw_pending; } records[R1_FIFO_CAPACITY];
    r1_vp_upload vp[R1_FIFO_CAPACITY];
    r1_surface_setup surface[R1_FIFO_CAPACITY];
} r1_fifo_trace;

static inline void r1_fifo_begin(r1_fifo_trace* t, uint32_t get, uint32_t put)
{
    ++t->sequence;
    t->begin = t->next = get;
    t->put = put;
    t->count = 0;
    t->gap = get >= put || ((get | put) & 3u);
    t->overflow = 0;
}

static inline void r1_fifo_note(r1_fifo_trace* t, uint32_t io, uint32_t word)
{
    if (t->count == R1_FIFO_CAPACITY) {
        t->overflow = 1;
        return;
    }
    t->records[t->count].io = io;
    t->records[t->count].word = word;
    t->records[t->count].payload = 0;
    t->records[t->count].second_payload = 0;
    t->records[t->count].payload_valid = 0;
    t->records[t->count].draw_pending = 0;
    t->vp[t->count].count = 0;
    t->surface[t->count].count = 0;
    ++t->count;
    const uint32_t count = (word >> 18) & 0x7ffu;
    const uint32_t bytes = (count + 1) * 4;
    /* Only linear method packets have a predictable next header. */
    if (io != t->next || (word & 0xa0030003u) || !count ||
        io >= t->put || bytes > t->put - io) {
        t->gap = 1;
        return;
    }
    t->next = io + bytes;
}

static inline int r1_fifo_matches(const r1_fifo_trace* t, uint64_t sequence, uint32_t ordinal,
                                  uint32_t io, uint32_t header)
{
    return !t->gap && !t->overflow && sequence == t->sequence &&
           ordinal < t->count && ordinal + 1 == t->count &&
           t->records[ordinal].io == io && t->records[ordinal].word == header &&
           !t->records[ordinal].payload_valid && !t->records[ordinal].draw_pending &&
           !t->vp[ordinal].count && !t->surface[ordinal].count;
}

enum { R1_BEGIN_END = 0x41808u, R1_DRAW_ARRAYS = 0x41814u, R1_DRAW_INDEX = 0x41824u };

/* Only publish an adjacent, single-draw triple. Native state is sampled before dispatch. */
static inline void r1_fifo_draw_word(r1_fifo_trace* t, uint64_t sequence, uint32_t ordinal,
                                     uint32_t io, uint32_t header, uint32_t value, int in_begin_end)
{
    if (!r1_fifo_matches(t, sequence, ordinal, io, header)) return;
    if (header == R1_BEGIN_END && value && value <= 10 && !in_begin_end) {
        t->records[ordinal].payload = value;
        t->records[ordinal].draw_pending = 1;
    } else if ((header == R1_DRAW_ARRAYS || header == R1_DRAW_INDEX) && in_begin_end &&
               ordinal && t->records[ordinal - 1].draw_pending == 1) {
        t->records[ordinal].payload = value;
        t->records[ordinal].draw_pending = 2;
    } else if (header == R1_BEGIN_END && !value && in_begin_end && ordinal >= 2 &&
               t->records[ordinal - 1].draw_pending == 2 && t->records[ordinal - 2].draw_pending == 1) {
        t->records[ordinal].payload = 0;
        for (uint32_t i = ordinal - 2; i <= ordinal; ++i) {
            t->records[i].draw_pending = 0;
            t->records[i].payload_valid = 1;
        }
    }
}

static inline void r1_surface_word(r1_surface_setup* setup, uint32_t i, uint32_t method, uint32_t v)
{
    if (i >= 5 || setup->count != i || method != 0x0200u + 4u * i) {
        setup->count = 6;
        return;
    }
    setup->words[i] = v;
    ++setup->count;
}

static inline uint32_t r1_fifo_decode_word(const uint8_t* be, uint32_t i, uint32_t method,
                                            r1_surface_setup* setup)
{
    const uint32_t v = (uint32_t)be[0] << 24 | (uint32_t)be[1] << 16 | (uint32_t)be[2] << 8 | be[3];
    if (setup) r1_surface_word(setup, i, method, v);
    return v;
}

static inline int r1_fifo_commit_surface(r1_fifo_trace* t, uint64_t sequence, uint32_t ordinal,
                                         uint32_t io, const r1_surface_setup* setup)
{
    if (setup->count != 5 || !r1_fifo_matches(t, sequence, ordinal, io, R1_SURFACE_SETUP)) return 0;
    t->surface[ordinal] = *setup;
    return 1;
}

static inline int r1_fifo_vp_eligible(uint32_t header, uint32_t count)
{
    const uint32_t method = header & 0x1ffcu;
    return count && count <= R1_VP_WORDS && header == ((count << 18) | method) &&
           method >= 0x0b80u && method + count * 4u <= 0x0c00u;
}

/* The upload and observer share the same four source bytes after feature coverage. */
static inline void r1_fifo_vp_store(uint8_t* dst, const uint8_t* be, r1_vp_upload* upload)
{
    const uint8_t b0 = be[3], b1 = be[2], b2 = be[1], b3 = be[0];
    dst[0] = b0;
    dst[1] = b1;
    dst[2] = b2;
    dst[3] = b3;
    if (upload && upload->count < R1_VP_WORDS)
        upload->words[upload->count++] = (uint32_t)b3 << 24 | (uint32_t)b2 << 16 | (uint32_t)b1 << 8 | b0;
}

static inline int r1_fifo_commit_vp(r1_fifo_trace* t, uint64_t sequence, uint32_t ordinal,
                                    uint32_t io, uint32_t header, const r1_vp_upload* upload)
{
    if (!r1_fifo_vp_eligible(header, upload->count) ||
        !r1_fifo_matches(t, sequence, ordinal, io, header)) return 0;
    t->vp[ordinal] = *upload;
    return 1;
}

/* One aligned subchannel-zero argument. NI affects correlation, not eligibility. */
static inline int r1_fifo_scalar(r1_fifo_trace* t, uint64_t sequence, uint32_t ordinal,
                                  uint32_t io, uint32_t header, uint32_t value)
{
    if ((header & ~(0x40000000u | 0x1ffcu)) != (1u << 18)) return 0;
    const uint32_t method = header & 0x1ffcu;
    switch (method) {
    case 0x0194u: /* Color A DMA, clip, format, pitch and offset */
    case 0x0200u:
    case 0x0204u:
    case 0x0208u:
    case 0x020cu:
    case 0x0210u:
    case 0x0324u:
    case 0x181cu: /* Index address and DMA */
    case 0x1820u:
    case 0x1d90u:
    case 0x1d94u:
    case 0x08e4u: /* FP binding/control, VP load/start and attribute masks */
    case 0x1d60u:
    case 0x1e9cu:
    case 0x1ea0u:
    case 0x1ff0u:
    case 0x1ff4u:
        break;
    default:
        if (!(method >= 0x1680u && method <= 0x16bcu) &&
            !(method >= 0x1740u && method <= 0x177cu)) return 0;
    }
    if (!r1_fifo_matches(t, sequence, ordinal, io, header)) return 0;
    t->records[ordinal].payload = value;
    t->records[ordinal].payload_valid = 1;
    return 1;
}

enum { R1_CLEAR_PAIR = (2u << 18) | 0x1d90u, R1_INDEX_PAIR = (2u << 18) | 0x181cu };
typedef struct { uint32_t header, first, second, seen; } r1_fifo_pair;

static inline int r1_fifo_pair_header(uint32_t header)
{
    return header == R1_CLEAR_PAIR || header == R1_INDEX_PAIR;
}

/* Packet-local scratch only. Never read the second argument ahead of dispatch. */
static inline void r1_pair_word(r1_fifo_pair* pair, uint32_t index, uint32_t method, uint32_t v)
{
    if (index == 0 && !pair->seen && (method == 0x1d90u || method == 0x181cu)) {
        pair->header = (2u << 18) | method;
        pair->first = v;
        pair->seen = 1;
    } else if (index == 1 && pair->seen == 1 && method == (pair->header & 0x1ffcu) + 4) {
        pair->second = v;
        pair->seen = 2;
    } else {
        pair->seen = 3;
    }
}

static inline int r1_fifo_commit_pair(r1_fifo_trace* t, uint64_t sequence, uint32_t ordinal,
                                      uint32_t io, const r1_fifo_pair* pair)
{
    if (pair->seen != 2 || !r1_fifo_pair_header(pair->header) ||
        !r1_fifo_matches(t, sequence, ordinal, io, pair->header)) return 0;
    t->records[ordinal].payload = pair->first;
    t->records[ordinal].second_payload = pair->second;
    t->records[ordinal].payload_valid = 1;
    return 1;
}

static inline void r1_fifo_finish(r1_fifo_trace* t, uint32_t cursor)
{
    if (cursor != t->put || t->next != t->put) t->gap = 1;
    for (uint32_t i = 0; i < t->count; ++i) {
        if (t->records[i].draw_pending) {
            t->records[i].payload = 0;
            t->records[i].draw_pending = 0;
        }
        if (t->gap || t->overflow) {
            t->records[i].payload_valid = 0;
            t->vp[i].count = 0;
            t->surface[i].count = 0;
        }
    }
}

static inline int r1_fifo_contiguous(const r1_fifo_trace* t)
{
    return t->count && !t->gap && !t->overflow && t->next == t->put;
}

#ifdef R1_FIFO_OBSERVER
#ifdef __cplusplus
extern "C"
#endif
int r1_fifo_try_snapshot(r1_fifo_trace* out);
#endif
