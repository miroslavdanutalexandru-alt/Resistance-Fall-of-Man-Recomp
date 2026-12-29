#include "../r1_chimera.h"
#include <array>
#include <cstdio>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

extern "C" int r1_chimera_fan(uint32_t* dst, uint32_t capacity,
                              uint32_t first, uint32_t count);

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

int replay_continuation(const char* path, bool guarded = false, bool histogram = false);
int main(int argc, char** argv)
{
    if (argc == 2 && !std::strcmp(argv[1], "--slice-test")) return replay_continuation(nullptr);
    if (argc == 3 && !std::strcmp(argv[1], "--replay")) return replay_continuation(argv[2]);
    if (argc == 3 && !std::strcmp(argv[1], "--guarded")) return replay_continuation(argv[2], true);
    if (argc == 3 && !std::strcmp(argv[1], "--histogram")) return replay_continuation(argv[2], false, true);
    if (argc != 1) return 2;
    std::array<uint32_t, 3 * 256> actual, expected;
    for (uint32_t count = 3; count <= 256; ++count) {
        const uint32_t size = (count - 2) * 3;
        for (uint32_t first : {0u, 12345u, UINT32_MAX - (count - 1)}) {
            rsx_strip_carry carry{};
            actual.fill(0xdeadbeef);
            expected = actual;
            CHECK(rsx_strip_assemble(&carry, 1, nullptr, first, count, 0, 0,
                                     expected.data(), size) == size);
            CHECK(r1_chimera_fan(actual.data(), size, first, count));
            CHECK(actual == expected);
        }
    }

    actual.fill(42);
    expected = actual;
    CHECK(!r1_chimera_fan(nullptr, 3, 0, 3));
    for (uint32_t count = 0; count < 3; ++count)
        CHECK(!r1_chimera_fan(actual.data(), 9, 0, count));
    CHECK(!r1_chimera_fan(actual.data(), 8, 5, 5));
    CHECK(!r1_chimera_fan(actual.data(), 9, UINT32_MAX - 3, 5));
    CHECK(!r1_chimera_fan(actual.data(), 9, 0, UINT32_MAX / 3 + 3));
    CHECK(actual == expected);

    // Preserve the original centre and previous rim when returning to RSX assembly.
    rsx_strip_carry carry{};
    CHECK(!rsx_strip_carry_begin(&carry, 1, 7, 10, 256, 1));
    CHECK(r1_chimera_begin_fan(&carry, actual.data(), 768, 10, 256));
    CHECK(rsx_strip_carry_begin(&carry, 1, 7, 266, 4, 1));
    CHECK(!r1_chimera_begin_fan(&carry, actual.data(), 768, 266, 4));
    CHECK(rsx_strip_assemble(&carry, 1, nullptr, 266, 4, 0, 0, actual.data(), 12) == 12);
    CHECK(actual[0] == 10 && actual[1] == 265 && actual[2] == 266);
    CHECK(actual[9] == 10 && actual[10] == 268 && actual[11] == 269);

    std::array<uint8_t, 4 * 256 + 1> bytes{};
    for (unsigned i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(37 * i + 5);
    for (uint32_t count : {1u, 63u, 64u, 65u, 256u}) {
        actual.fill(42);
        uint32_t lo = 123456, hi = 654321;
        const auto src = bytes.data() + 1;
        CHECK(!r1_chimera_decode(src, count, 1, 1, actual.data(), &lo, &hi));
        CHECK(!r1_chimera_decode(src, count, 0, 1, actual.data(), &lo, &hi));
        CHECK(actual == expected && lo == 123456 && hi == 654321);
        CHECK(r1_chimera_decode(src, count, 0, 0, actual.data(), &lo, &hi));
        uint32_t min = 123456, max = 654321;
        for (uint32_t k = 0; k < count; ++k) {
            uint32_t v = 0;
            for (unsigned j = 0; j < 4; ++j) v = (v << 8) | src[4 * k + j];
            CHECK(actual[k] == v);
            if (v < min) min = v;
            if (v > max) max = v;
        }
        CHECK(actual[count] == 42 && lo == min && hi == max);
    }
    const bool avx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
    for (uint32_t count = 1; count <= 257; ++count) {
        uint32_t lo = UINT32_MAX, hi = 0;
        actual.fill(42);
        const auto src = bytes.data() + 1;
        const bool admitted = r1_chimera_decode(src, count, 1, 0, actual.data(), &lo, &hi);
        CHECK(admitted == (avx2 && count >= 16 && count <= 256));
        if (!admitted) {
            CHECK(actual == expected && lo == UINT32_MAX && hi == 0);
            continue;
        }
        uint32_t min = UINT32_MAX, max = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t v = (uint32_t(src[i * 2]) << 8) | src[i * 2 + 1];
            CHECK(actual[i] == v);
            if (v < min) min = v;
            if (v > max) max = v;
        }
        CHECK(actual[count] == 42 && lo == min && hi == max);
    }
    if (avx2) {
        // With restart disabled 0xffff is data, not a cut. Bounds span joined batches.
        bytes.fill(0xff);
        uint32_t lo = UINT32_MAX, hi = 0;
        CHECK(r1_chimera_decode(bytes.data(), 16, 1, 0, actual.data(), &lo, &hi));
        CHECK(lo == 65535 && hi == 65535 && actual[15] == 65535);
        bytes.fill(0x80);
        bytes[32] = bytes[33] = 0;
        CHECK(r1_chimera_decode(bytes.data(), 17, 1, 0, actual.data(), &lo, &hi));
        CHECK(lo == 0 && hi == 65535 && actual[16] == 0);
    }
    return 0;
}
