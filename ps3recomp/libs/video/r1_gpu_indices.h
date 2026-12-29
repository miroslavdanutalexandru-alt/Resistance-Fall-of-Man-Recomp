#ifndef R1_GPU_INDICES_H
#define R1_GPU_INDICES_H

#include <stdint.h>
#include <string.h>

enum { R1_GPU_INDEX_MAX = 2048, R1_GPU_INDEX_SLOTS = 32, R1_GEO_INDEX_MAX = 32768 };
typedef struct {
    uint32_t generation, parity, used;
    uint32_t first[R1_GPU_INDEX_SLOTS], length[R1_GPU_INDEX_SLOTS];
    uint32_t saved[R1_GPU_INDEX_SLOTS][R1_GPU_INDEX_MAX];
    /* Only the open draw needs the longer span. Never enlarge the alias table. */
    uint32_t pending[R1_GEO_INDEX_MAX];
} r1_gpu_indices;

static inline unsigned r1_gpu_index_limit(int share, int geometry, unsigned count)
{
    const unsigned limit = geometry ? R1_GEO_INDEX_MAX : share ? R1_GPU_INDEX_MAX : 0;
    return count && count <= limit ? limit : 0;
}

/* A failed extension must leave the accepted prefix intact. Spill it before
 * switching to direct writes, even if the next decode subsequently fails. */
static inline uint32_t* r1_gpu_index_append(r1_gpu_indices* table, uint32_t* dst,
                                            unsigned accepted, unsigned count, unsigned* staged)
{
    if (*staged) {
        if (accepted <= *staged && count <= *staged - accepted) return table->pending + accepted;
        memcpy(dst, table->pending, accepted * sizeof *dst);
        *staged = 0;
    }
    return dst + accepted;
}

/* Called only after the last extension. Keep the producer reservation even
 * on hits: a later CPU draw must see exactly the original adjacency. */
static inline uint32_t r1_gpu_index_seal(r1_gpu_indices* table, uint32_t* ring,
                                         uint32_t generation, uint32_t parity,
                                         uint32_t first, uint32_t n)
{
    if (!n || n > R1_GPU_INDEX_MAX) return first;
    if (generation != table->generation || parity != table->parity) {
        table->generation = generation;
        table->parity = parity;
        table->used = 0;
    }
    const size_t bytes = n * sizeof *ring;
    for (unsigned i = 0; i < table->used; ++i) {
        if (table->length[i] == n && first >= n && table->first[i] <= first - n &&
            table->saved[i][0] == table->pending[0] &&
            !memcmp(table->saved[i], table->pending, bytes))
            return table->first[i];
    }
    memcpy(ring + first, table->pending, bytes);
    if (table->used < R1_GPU_INDEX_SLOTS) {
        const unsigned i = table->used++;
        table->first[i] = first;
        table->length[i] = n;
        memcpy(table->saved[i], table->pending, bytes);
    }
    return first;
}

static inline uint32_t r1_gpu_index_publish(r1_gpu_indices* table, uint32_t* ring,
                                            uint32_t generation, uint32_t parity,
                                            uint32_t first, uint32_t n, int share)
{
    if (share && n <= R1_GPU_INDEX_MAX)
        return r1_gpu_index_seal(table, ring, generation, parity, first, n);
    memcpy(ring + first, table->pending, n * sizeof *ring);
    return first;
}
#endif
