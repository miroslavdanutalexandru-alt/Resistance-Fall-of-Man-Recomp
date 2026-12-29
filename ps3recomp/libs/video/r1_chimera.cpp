#include "r1_chimera.h"
#include "streaming/nv40_swap.hpp"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace chimera::vk {
void index_bounds_avx2(std::byte*, const std::byte*, size_t, unsigned, uint32_t&, uint32_t&) noexcept;
}

extern "C" int r1_chimera_fan(uint32_t*, uint32_t, uint32_t, uint32_t);
extern "C" uint64_t r1_chimera_table_count();
void r1_chimera_widen(const uint8_t*, uint32_t, uint32_t*, uint32_t&, uint32_t&) noexcept;

namespace {
using Counter = std::atomic<uint64_t>;
Counter decoded{}, decoded16{}, reference16{}, referenceRestart{}, fans{}, referenceFan{}, presents{}, failures{};
void note(Counter& counter) { counter.fetch_add(1, std::memory_order_relaxed); }
}

int r1_chimera_decode(const uint8_t* src, uint32_t count, int is16, int restart,
                      uint32_t* dst, uint32_t* low, uint32_t* high)
{
    if (restart) { note(referenceRestart); return 0; }
    if (!count) return 0;
    uint32_t lo = *low, hi = *high;
    if (is16) {
        static const bool avx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
        if (!avx2 || count < 16 || count > 256) { note(reference16); return 0; }
        // Chimera preserves width. R1's D3D12 ring needs 32-bit indices, including the tail.
        const uint32_t bulk = count & ~15u;
        static const bool fused = [] {
            const auto value = std::getenv("R1_CHIMERA_FUSED");
            const bool enabled = value && !std::strcmp(value, "1");
            std::fprintf(stderr, "[R1-Chimera] fused16=%d\n", int(enabled));
            return enabled;
        }();
        if (fused) {
            r1_chimera_widen(src, bulk, dst, lo, hi);
        } else {
            alignas(32) uint16_t packed[256];
            chimera::vk::index_bounds_avx2(reinterpret_cast<std::byte*>(packed),
                reinterpret_cast<const std::byte*>(src), bulk * 2, 2, lo, hi);
            for (uint32_t i = 0; i < bulk; ++i) dst[i] = packed[i];
        }
        for (uint32_t i = bulk; i < count; ++i) {
            const uint32_t v = (uint32_t(src[i * 2]) << 8) | src[i * 2 + 1];
            dst[i] = v;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        *low = lo;
        *high = hi;
        note(decoded16);
        return 1;
    }
    // Guest input may be unaligned. Reduce in cache, never read back the WC upload heap.
    uint32_t words[64];
    while (count) {
        const auto n = std::min(count, 64u);
        std::memcpy(words, src, n * sizeof(uint32_t));
        chimera::nv40_copy_data_swap_u32(words, words, n);
        for (uint32_t i = 0; i < n; ++i) {
            lo = std::min(lo, words[i]);
            hi = std::max(hi, words[i]);
        }
        std::memcpy(dst, words, n * sizeof(uint32_t));
        dst += n;
        src += n * sizeof(uint32_t);
        count -= n;
    }
    *low = lo;
    *high = hi;
    note(decoded);
    return 1;
}

int r1_chimera_begin_fan(rsx_strip_carry* carry, uint32_t* dst, uint32_t capacity,
                         uint32_t first, uint32_t count)
{
    if (carry->seg || count < 3 || !r1_chimera_fan(dst, capacity, first, count)) {
        note(referenceFan);
        return 0;
    }
    carry->seg = count;
    carry->c0 = first;
    carry->a = first + count - 2;
    carry->b = first + count - 1;
    note(fans);
    return 1;
}

void r1_chimera_present(int ok)
{
    if (!ok) note(failures);
    const auto n = ok ? presents.fetch_add(1, std::memory_order_relaxed) + 1 : presents.load();
    if (ok ? (n != 1 && n % 300) : failures.load() != 1) return;
    std::fprintf(stderr, "[R1-Chimera] decode16=%llu decode32=%llu ref16=%llu refRestart=%llu "
                 "fan=%llu refFan=%llu morton=%llu dxgiOK=%llu dxgiOther=%llu\n",
                 decoded16.load(), decoded.load(), reference16.load(), referenceRestart.load(), fans.load(),
                 referenceFan.load(), r1_chimera_table_count(), n, failures.load());
}
