#pragma once

#include "r1_ce_consumer.h"
#include "r1_fifo_observer.h"
#include "r1_ce_mapping.h"
#include "rsx_test_programs.h"
#include <cstring>
#include <utility>

namespace r1_ce {

enum class DrawPhase { pending, complete };

constexpr bool indexed_vertices(std::span<const std::uint8_t> bytes, unsigned width,
                                unsigned& low, unsigned& high)
{
    if ((width != 2 && width != 4) || bytes.empty() || bytes.size() % width) return false;
    low = ~0u;
    high = 0;
    while (!bytes.empty()) {
        unsigned index = 0;
        for (auto byte : bytes.first(width)) index = (index << 8) | byte;
        if (index < low) low = index;
        if (index > high) high = index;
        bytes = bytes.subspan(width);
    }
    return true;
}

// Only the fixture's two MOV instructions, one fragment MOV and interleaved float4s.
// Do not apply these bounds to arbitrary shader programs or vertex layouts.
inline bool triangle_inputs(const r1_fifo_trace& t, const Snapshot& image, DrawInputs& inputs,
                            DrawPhase phase)
{
    if (t.gap || t.overflow || t.count < 14 || t.count > 17) return false;
    // A completed pair and a pending split draw both have 16 records.
    const auto* r = t.records;
    const bool paired = r[12].word == R1_INDEX_PAIR;
    const bool indexed = paired || r[12].word == 0x4181c;
    const unsigned begin = paired ? 13 : indexed ? 14 : 12;
    const bool complete = phase == DrawPhase::complete;
    if (t.count != begin + (complete ? 3u : 2u)) return false;
    constexpr unsigned headers[] = {0x40194, R1_SURFACE_SETUP, 0x41e9c, 0x200b80, 0x41ea0,
        0x408e4, 0x41d60, 0x40324, 0x41680, 0x41740, 0x4168c, 0x4174c, 0x4181c, 0x41820};
    std::uint64_t io = t.begin;
    for (unsigned i = 0; i < begin; ++i) {
        const unsigned h = paired && i == 12 ? unsigned(R1_INDEX_PAIR) : headers[i];
        if (r[i].word != h || r[i].io != io ||
            (i != 1 && i != 3 && !r[i].payload_valid) ||
            (h != R1_INDEX_PAIR && r[i].second_payload)) return false;
        io += 4 * (1 + (h >> 18));
    }
    if (io + 24 != t.put || t.next != io + (complete ? 24 : 16) ||
        r[begin].io != io || r[begin].word != R1_BEGIN_END || r[begin].payload != 5 ||
        r[begin + 1].io != io + 8 || r[begin + 1].word != (indexed ? R1_DRAW_INDEX : R1_DRAW_ARRAYS))
        return false;
    if (complete) {
        const auto& end = r[begin + 2];
        if (!r[begin].payload_valid || !r[begin + 1].payload_valid || !end.payload_valid ||
            r[begin].draw_pending || r[begin + 1].draw_pending || end.draw_pending ||
            end.word != R1_BEGIN_END || end.io != io + 16 || end.payload) return false;
    } else if (r[begin].draw_pending != 1 || r[begin + 1].draw_pending != 2 ||
               r[begin].payload_valid || r[begin + 1].payload_valid) return false;
    const auto* s = t.surface[1].words;
    if (r[0].payload != 0xfeed0000 || t.surface[1].count != 5 ||
        s[0] != (256u << 16) || s[1] != (256u << 16) || s[2] != 0x108 ||
        s[3] != (s[0] >> 16) * 4 || (s[4] & 3) || r[2].payload || r[4].payload ||
        t.vp[3].count != 8 || r[6].payload != 0x40 || r[7].payload != 0x01010101 ||
        r[9].payload != 0x2042 || r[11].payload != 0x2042) return false;
    u8 vp[32];
    rsx_test_vp_mov_out(vp, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);
    rsx_test_vp_mov_out(vp + 16, 3, RSX_TEST_VP_SWZ_IDENT, 1, 1);
    if (std::memcmp(t.vp[3].words, vp, sizeof vp)) return false;
    const unsigned fp = r[5].payload, base = r[8].payload;
    const unsigned arg = r[begin + 1].payload;
    const unsigned first = arg & 0xffffffu, count = (arg >> 24) + 1;
    const unsigned stride = (r[9].payload >> 8) & 0xff;
    if ((fp & 15) != 2 || !(base & 0x80000000u) || (base & 3) || base > 0xffffffefu ||
        r[10].payload != base + 16 || count != 3) return false;
    DrawSpan indices{};
    unsigned low = first, high = first + count - 1;
    if (indexed) {
        const unsigned dma = paired ? r[12].second_payload : r[13].payload;
        if (dma != 0x11 && dma != 0x01) return false;
        const unsigned width = dma == 0x11 ? 2 : 4;
        const auto offset = std::uint64_t(r[12].payload) + std::uint64_t(width) * first;
        if (offset % width || offset + width * count > (1ull << 32)) return false;
        indices = {1, unsigned(offset), width * count};
        const auto bytes = image.copy(1, indices.offset, indices.size);
        if (bytes.size() != indices.size || !indexed_vertices(bytes, width, low, high)) return false;
    }
    const auto start = std::uint64_t(base & 0x7fffffffu) + std::uint64_t(low) * stride;
    const auto size = (std::uint64_t(high) - low + 1) * stride;
    if (start + size > (1ull << 31)) return false;
    inputs = {indexed ? 0x1824u : 0x1814u, {1, fp & ~3u, 16}, {1, unsigned(start), unsigned(size)},
              {0, s[4], s[3] * (s[1] >> 16)}, indices};
    return true;
}

// Offline only. Pin the publication at DRAW; never reacquire it at END.
class OfflineDrawCapture {
public:
    OfflineDrawCapture() = default;
    OfflineDrawCapture(const OfflineDrawCapture&) = delete;
    OfflineDrawCapture& operator=(const OfflineDrawCapture&) = delete;

    bool pin(const r1_fifo_trace& trace, const OfflineMemory& memory)
    {
        if (attempted) return false;
        attempted = true;
        const auto epoch = r1_ce_mapping_epoch();
        const auto image = memory.acquire();
        if (!triangle_inputs(trace, image, inputs, DrawPhase::pending)) return false;
        ordinal = trace.count - 1;
        const auto& begin = trace.records[ordinal - 1];
        const auto& draw = trace.records[ordinal];
        sequence = trace.sequence;
        io = draw.io;
        primitive = begin.payload;
        header = draw.word;
        argument = draw.payload;
        auto selected = image.select_draw(epoch, inputs);
        u8 fp[16];
        rsx_test_fp_mov_r0_col0(fp, RSX_TEST_FP_SWZ(2,1,0,3));
        const auto bytes = selected.copy(inputs.fragment.location, inputs.fragment.offset, sizeof fp);
        if (bytes.size() != sizeof fp || std::memcmp(bytes.data(), fp, sizeof fp)) return false;
        pinned = std::move(selected);
        return pinned.current();
    }

    Snapshot finish(const r1_fifo_trace& trace, unsigned cursor)
    {
        Snapshot result = std::exchange(pinned, Snapshot{});
        DrawInputs final{};
        if (!result.current() || cursor != trace.put || !r1_fifo_contiguous(&trace) || trace.sequence != sequence ||
            trace.count != ordinal + 2 || !triangle_inputs(trace, result, final, DrawPhase::complete) ||
            final.indices.offset != inputs.indices.offset || final.indices.size != inputs.indices.size ||
            final.vertices.size != inputs.vertices.size ||
            final.fragment.offset != inputs.fragment.offset || final.vertices.offset != inputs.vertices.offset ||
            final.surface.offset != inputs.surface.offset) return {};
        const auto& begin = trace.records[ordinal - 1];
        const auto& draw = trace.records[ordinal];
        if (draw.io != io || draw.word != header || begin.payload != primitive || draw.payload != argument) return {};
        return result;
    }

private:
    bool attempted = false;
    std::uint64_t sequence = 0;
    unsigned ordinal = 0, io = 0, primitive = 0, header = 0, argument = 0;
    Snapshot pinned;
    DrawInputs inputs{};
};

}
