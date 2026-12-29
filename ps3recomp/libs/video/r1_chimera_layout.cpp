#ifdef R1_CHIMERA
#include <algorithm>
#include <atomic>
#include <bit>
#include <stdint.h>

namespace r1_chimera {
using U = uint32_t;
#include "streaming/morton138.inl"
static std::atomic<uint64_t> tables{};
}

extern "C" uint64_t r1_chimera_table_count()
{
    return r1_chimera::tables.load(std::memory_order_relaxed);
}

extern "C" int r1_chimera_morton_tables(uint32_t* tx, uint32_t* ty,
                                        uint32_t w, uint32_t h, uint32_t step)
{
    if (!tx || !ty || (step != 1 && step != 4) ||
        w < step || h < step || w > 4096 || h > 4096 ||
        !std::has_single_bit(w) || !std::has_single_bit(h))
        return 0;

    // Block tables still address texels, not block indices.
    for (uint32_t x = 0; x < w / step; ++x)
        tx[x] = r1_chimera::morton(x * step, 0, w, h);
    for (uint32_t y = 0; y < h / step; ++y)
        ty[y] = r1_chimera::morton(0, y * step, w, h);
    r1_chimera::tables.fetch_add(1, std::memory_order_relaxed);
    return 1;
}
#endif
