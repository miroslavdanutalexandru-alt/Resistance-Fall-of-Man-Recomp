#ifndef R1_GEOMETRY_SPANS_H
#define R1_GEOMETRY_SPANS_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { R1_SPAN_SIZE = 2048, R1_SPAN_LIMIT = 32 };
typedef struct {
    unsigned count, lengths[R1_SPAN_LIMIT];
    uint32_t indices[R1_SPAN_LIMIT][R1_SPAN_SIZE];
} r1_geometry_spans;

/* Producer only. Workers read the returned range, never the directory.
 * No eviction until every outstanding conversion has finished. */
static inline const uint32_t* r1_span_acquire(r1_geometry_spans* spans, const uint32_t* src,
                                             unsigned n, int* shared)
{
    *shared = 0;
    if (!spans || !n || n > R1_SPAN_SIZE) return NULL;
    for (unsigned i = 0; i < spans->count; ++i) {
        if (spans->lengths[i] < n) continue;
        const uint32_t* data = spans->indices[i];
        /* Relative indices are unique, but not necessarily sorted. Only
         * compare a contained range when both endpoints agree. */
        const unsigned last = spans->lengths[i] - n;
        unsigned offset = 0;
        while (offset <= last && data[offset] != src[0]) ++offset;
        if (offset > last) continue;
        if (data[offset + n - 1] == src[n - 1] && !memcmp(data + offset, src, n * sizeof *src)) {
            *shared = 1;
            return data + offset;
        }
    }
    if (spans->count == R1_SPAN_LIMIT) return NULL;
    const unsigned slot = spans->count++;
    spans->lengths[slot] = n;
    memcpy(spans->indices[slot], src, n * sizeof *src);
    return spans->indices[slot];
}

static inline uint32_t* r1_span_private_copy(const uint32_t* src, unsigned n)
{
    if (!n || n > R1_SPAN_SIZE) return NULL;
    uint32_t* copy = (uint32_t*)malloc(n * sizeof *copy);
    if (copy) memcpy(copy, src, n * sizeof *copy);
    return copy;
}

static inline void r1_span_drain(r1_geometry_spans* spans, unsigned outstanding)
{
    if (spans && !outstanding) spans->count = 0;
}
#endif
