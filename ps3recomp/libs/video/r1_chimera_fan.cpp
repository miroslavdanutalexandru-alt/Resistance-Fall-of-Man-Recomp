#include "streaming/nv40_draw.hpp"

namespace {
enum class Primitive { line_loop, polygon, triangle_fan, quads };
}

// Fresh non-indexed fans only. The caller retains and advances RSX carry state.
extern "C" int r1_chimera_fan(uint32_t* dst, uint32_t capacity,
                              uint32_t first, uint32_t count)
{
    if (!dst || count < 3 || count - 2 > capacity / 3 ||
        first > UINT32_MAX - (count - 1))
        return 0;

    chimera::nv40_expand_vertices(dst, Primitive::triangle_fan, count);
    if (first) {
        const uint32_t size = (count - 2) * 3;
        for (uint32_t i = 0; i < size; ++i)
            dst[i] += first;
    }
    return 1;
}
