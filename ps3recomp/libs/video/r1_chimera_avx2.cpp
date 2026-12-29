#include <immintrin.h>
#include <cstdint>

// R1 version of the NV40 scan. Only complete blocks, without restart, reach here.
void r1_chimera_widen(const uint8_t* src, uint32_t bulk, uint32_t* dst,
                      uint32_t& low, uint32_t& high) noexcept
{
    const auto swap = _mm256_broadcastsi128_si256(
        _mm_setr_epi8(1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14));
    auto lo = _mm256_set1_epi16(-1);
    auto hi = _mm256_setzero_si256();
    for (uint32_t i = 0; i < bulk; i += 16) {
        const auto x = _mm256_shuffle_epi8(
            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + 2 * i)), swap);
        lo = _mm256_min_epu16(lo, x);
        hi = _mm256_max_epu16(hi, x);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i),
                            _mm256_cvtepu16_epi32(_mm256_castsi256_si128(x)));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i + 8),
                            _mm256_cvtepu16_epi32(_mm256_extracti128_si256(x, 1)));
    }
    const auto min8 = _mm_min_epu16(_mm256_castsi256_si128(lo), _mm256_extracti128_si256(lo, 1));
    const auto max8 = _mm_max_epu16(_mm256_castsi256_si128(hi), _mm256_extracti128_si256(hi, 1));
    const uint32_t mn = _mm_extract_epi16(_mm_minpos_epu16(min8), 0);
    const uint32_t mx = 65535u - _mm_extract_epi16(_mm_minpos_epu16(
        _mm_xor_si128(max8, _mm_set1_epi16(-1))), 0);
    if (mn < low) low = mn;
    if (mx > high) high = mx;
}
