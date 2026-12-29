#ifndef R1_TEXTURE_LIFETIME_H
#define R1_TEXTURE_LIFETIME_H

#include <stdint.h>

/* Render-thread only, one zero-initialized pool per device. These are
 * allocations, NOT content hits. Only retire unlinked VP default-heap
 * textures in PIXEL_SHADER_RESOURCE state, never upload buffers or RTs. */
enum {
    R1_TEXTURE_CAPACITY = 64,
    R1_TEXTURE_BYTES = 64 * 1024 * 1024,
    R1_TEXTURE_AGE = 600
};

typedef struct {
    uint32_t width, height, format, mips, slices;
} r1_texture_shape;

typedef struct {
    void *resource;
    r1_texture_shape shape;
    uint64_t bytes;
    uint32_t stamp;
} r1_texture_entry;

typedef struct {
    int enabled;
    unsigned count;
    uint64_t bytes;
    r1_texture_entry entries[R1_TEXTURE_CAPACITY];
} r1_texture_pool;

/* Transfer one owning reference on success; otherwise use grave_defer.
 * bytes is allocation size, not the compressed guest footprint. */
static inline int r1_texture_retire(r1_texture_pool *p, void *resource,
                                    r1_texture_shape shape, uint64_t bytes,
                                    uint32_t submitted)
{
    if (!p->enabled || !resource || !bytes || bytes > R1_TEXTURE_BYTES - p->bytes ||
        p->count >= R1_TEXTURE_CAPACITY || submitted == UINT32_MAX ||
        !shape.width || !shape.height || !shape.format || !shape.mips ||
        !(shape.slices == 1 || (shape.slices == 6 && shape.mips == 1)))
        return 0;
    r1_texture_entry *e = &p->entries[p->count++];
    e->resource = resource;
    e->shape = shape;
    e->bytes = bytes;
    e->stamp = submitted;
    p->bytes += bytes;
    return 1;
}

static inline void *r1_texture_remove_at(r1_texture_pool *p, unsigned i)
{
    void *resource = p->entries[i].resource;
    p->bytes -= p->entries[i].bytes;
    p->entries[i] = p->entries[--p->count];
    return resource;
}

/* Like grave_flush: the recording batch is stamp + 1, so equality is
 * unsafe. Take transfers ownership for a full overwrite of ALL subresources
 * via PSR -> COPY_DEST -> PSR. Never publish the slot before that copy. */
static inline void *r1_texture_take(r1_texture_pool *p, r1_texture_shape shape,
                                   uint32_t done)
{
    if (!p->enabled) return 0;
    for (unsigned i = 0; i < p->count; ++i) {
        const r1_texture_entry *e = &p->entries[i];
        if (done > e->stamp && e->shape.width == shape.width &&
            e->shape.height == shape.height && e->shape.format == shape.format &&
            e->shape.mips == shape.mips && e->shape.slices == shape.slices)
            return r1_texture_remove_at(p, i);
    }
    return 0;
}

static inline void r1_texture_collect(r1_texture_pool *p, uint32_t done,
                                      void (*release)(void *))
{
    for (unsigned i = p->count; i; ) {
        uint32_t stamp = p->entries[--i].stamp;
        if (done > stamp && (!p->enabled || done - stamp >= R1_TEXTURE_AGE))
            release(r1_texture_remove_at(p, i));
    }
}

/* Only after successful device idle and discarding unsubmitted lists. */
static inline void r1_texture_drain_idle(r1_texture_pool *p, void (*release)(void *))
{
    p->enabled = 0;
    while (p->count)
        release(r1_texture_remove_at(p, p->count - 1));
}

#endif
