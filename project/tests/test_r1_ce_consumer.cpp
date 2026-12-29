#include "r1_ce_consumer.h"
#include "r1_ce_mapping.h"
#include "r1_ce_draw_capture.h"
#include "cellGcmSys.h"
#include "rsx_test_programs.h"
#include <chimera_ce.h>
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

static_assert([] {
    constexpr u8 data[]{0, 1, 0, 3, 0, 1, 0, 2, 0xff, 0xff, 0xff, 0xff};
    unsigned low{}, high{};
    return r1_ce::indexed_vertices(data, 4, low, high) && low == 0x10002 && high == 0xffffffffu &&
           r1_ce::indexed_vertices(data, 2, low, high) && low == 1 && high == 0xffff &&
           !r1_ce::indexed_vertices(std::span(data).first(10), 4, low, high);
}());

static r1_ce::Snapshot capture_triangle(r1_ce::OfflineMemory& memory, unsigned width, bool paired,
                                        std::span<const r1_ce::Range> ranges, r1_fifo_trace& trace)
{
    const bool indexed = width != 0;
    const unsigned dma = width == 4 ? 1 : 0x11;
    enum Case { republish, overwrite, changed_argument, changed_setup, different_walk, stalled, valid };
    if (!memory.publish(ranges)) return {};
    for (int mode = republish; mode <= valid; ++mode) {
        r1_ce::OfflineDrawCapture capture;
        r1_fifo_begin(&trace, 0, paired ? 176 : indexed ? 180 : 164);
        auto scalar = [&](unsigned method, unsigned value) {
            const auto io = trace.next, ordinal = trace.count, h = (1u << 18) | method;
            r1_fifo_note(&trace, io, h);
            return r1_fifo_scalar(&trace, trace.sequence, ordinal, io, h, value);
        };
        if (!scalar(0x194, 0xfeed0000)) return {};
        const r1_surface_setup surface{5, {256u << 16, 256u << 16, 0x108, 1024, ranges[0].offset}};
        r1_fifo_note(&trace, trace.next, R1_SURFACE_SETUP);
        if (!r1_fifo_commit_surface(&trace, trace.sequence, 1, trace.records[1].io, &surface) ||
            !scalar(0x1e9c, 0)) return {};
        r1_vp_upload vp{8, {}};
        auto* code = reinterpret_cast<u8*>(vp.words);
        rsx_test_vp_mov_out(code, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);
        rsx_test_vp_mov_out(code + 16, 3, RSX_TEST_VP_SWZ_IDENT, 1, 1);
        r1_fifo_note(&trace, trace.next, 0x200b80);
        const auto base = ranges[3].offset | 0x80000000u;
        if (!r1_fifo_commit_vp(&trace, trace.sequence, 3, trace.records[3].io, 0x200b80, &vp) ||
            !scalar(0x1ea0, 0) || !scalar(0x8e4, ranges[2].offset | 2) || !scalar(0x1d60, 0x40) ||
            !scalar(0x324, 0x01010101) || !scalar(0x1680, base) || !scalar(0x1740, 0x2042) ||
            !scalar(0x168c, base + 16) || !scalar(0x174c, 0x2042)) return {};
        auto draw_word = [&](unsigned h, unsigned value, int active) {
            const auto io = trace.next, ordinal = trace.count;
            r1_fifo_note(&trace, io, h);
            r1_fifo_draw_word(&trace, trace.sequence, ordinal, io, h, value, active);
        };
        if (paired) {
            const auto io = trace.next, ordinal = trace.count;
            r1_fifo_note(&trace, io, R1_INDEX_PAIR);
            r1_fifo_pair pair{};
            r1_pair_word(&pair, 0, 0x181c, ranges[4].offset);
            r1_pair_word(&pair, 1, 0x1820, dma);
            if (!r1_fifo_commit_pair(&trace, trace.sequence, ordinal, io, &pair)) return {};
        } else if (indexed && (!scalar(0x181c, ranges[4].offset) || !scalar(0x1820, dma))) return {};
        draw_word(R1_BEGIN_END, 5, 0);
        const auto draw = trace.count;
        draw_word(indexed ? R1_DRAW_INDEX : R1_DRAW_ARRAYS, (2u << 24) | unsigned(indexed), 1);
        if (mode == valid) {
            auto rejected = [&](auto mutate) {
                auto bad = trace;
                mutate(bad);
                r1_ce::OfflineDrawCapture invalid;
                return !invalid.pin(bad, memory);
            };
            if (!rejected([](auto& t) { t.surface[1].words[3] -= 4; }) ||
                !rejected([](auto& t) { t.vp[3].words[7] ^= 1; }) ||
                !rejected([](auto& t) { t.records[5].payload += 16; }) ||
                !rejected([](auto& t) { t.records[9].payload_valid = 0; }) ||
                !rejected([](auto& t) { t.records[10].payload += 4; }) ||
                !rejected([](auto& t) { t.records[11].payload = 0x1042; }) ||
                !rejected([draw](auto& t) { t.records[draw].payload |= 0xffffff; })) return {};
            if (indexed) {
                if (!rejected([paired](auto& t) {
                        if (paired) t.records[12].second_payload = 0x21;
                        else t.records[13].payload = 0x21;
                    }) ||
                    !rejected([paired](auto& t) { t.records[12].word = paired ? 0x4181cu : unsigned(R1_INDEX_PAIR); }) ||
                    !rejected([](auto& t) { t.records[12].payload_valid = 0; }) ||
                    !rejected([](auto& t) { t.records[12].word |= 0x40000000u; }) ||
                    !rejected([](auto& t) { t.records[13].io += 4; }) ||
                    !rejected([](auto& t) { t.records[12].payload |= 1; }) ||
                    !rejected([](auto& t) { t.records[12].payload = 0xfffffffe; }) ||
                    !rejected([](auto& t) { t.records[12].payload += 2; }) ||
                    !rejected([draw](auto& t) { t.records[draw].payload &= 0xff000000; })) return {};
            } else {
                auto shifted = trace;
                shifted.records[draw].payload |= 2;
                r1_ce::DrawInputs derived{};
                if (!r1_ce::triangle_inputs(shifted, memory.acquire(), derived, r1_ce::DrawPhase::pending) ||
                    derived.vertices.offset != ranges[3].offset + 64 || derived.vertices.size != 96) return {};
            }
        }
        const auto epoch = r1_ce_mapping_epoch();
        if (!capture.pin(trace, memory)) return {};
        if (mode == republish && !memory.publish(ranges)) return {};
        if (mode == overwrite) {
            const auto& range = ranges[indexed ? 4 : 3];
            const unsigned delta = width;
            if (!memory.write(1, range.offset + delta, range.bytes.subspan(delta, 4))) return {};
        }
        if (epoch != r1_ce_mapping_epoch() || capture.pin(trace, memory)) return {};
        draw_word(R1_BEGIN_END, 0, 1);
        const unsigned cursor = mode == stalled ? trace.put - 4 : trace.put;
        r1_fifo_finish(&trace, cursor);
        if (mode == valid) {
            r1_ce::OfflineDrawCapture late;
            if (late.pin(trace, memory)) return {};
        }
        if (mode == changed_argument) trace.records[draw].payload ^= 1;
        if (mode == changed_setup) trace.surface[1].words[4] += 4;
        if (mode == different_walk) ++trace.sequence;
        auto result = capture.finish(trace, cursor);
        if (capture.finish(trace, cursor).current()) return {};
        if (mode == valid) return result;
        if (result.current()) return {};
    }
    return {};
}

int main(int argc, char** argv)
{
    const bool probe_depth = argc == 2 && !std::strcmp(argv[1], "--depth");
    const bool missing_flush = argc == 2 && !std::strcmp(argv[1], "--missing-flush");
    const bool missing_present = argc == 2 && !std::strcmp(argv[1], "--missing-present");
    const bool paired = argc == 2 && (!std::strcmp(argv[1], "--draw-be16-pair") ||
                                      !std::strcmp(argv[1], "--draw-be32-pair"));
    const bool be32 = argc == 2 && (!std::strcmp(argv[1], "--draw-be32") ||
                                    !std::strcmp(argv[1], "--draw-be32-pair"));
    const bool be16 = argc == 2 && (!std::strcmp(argv[1], "--draw-be16") ||
                                    !std::strcmp(argv[1], "--draw-be16-pair"));
    const unsigned width = be32 ? 4 : be16 ? 2 : 0;
    const bool draw_snapshot = width || (argc == 2 && !std::strcmp(argv[1], "--draw-snapshot"));
    const bool fp_short = draw_snapshot || (argc == 2 && !std::strcmp(argv[1], "--fp-short"));
    const bool fp_edge = fp_short || (argc == 2 && !std::strcmp(argv[1], "--fp-edge"));
    if (argc != 1 && !probe_depth && !missing_flush && !missing_present && !fp_edge) return 33;
    if (_putenv_s("PS3RECOMP_VULKAN_HEADLESS", "1")) return 1;
    static const std::uint8_t pixels[256 * 1024]{};
    const r1_ce::Range local{0, 0x40000, pixels};
    static std::uint8_t main_pixels[sizeof pixels]{};
    if (missing_flush || missing_present || fp_edge) {
        const float vertices[][8] = {
            {-1, -1, 0.5f, 1, 1, 0, 0, 1},
            { 1, -1, 0.5f, 1, 1, 0, 0, 1},
            { 0,  1, 0.5f, 1, 1, 0, 0, 1}
        };
        unsigned offset = 0;
        for (const auto& vertex : vertices) {
            for (float value : vertex) {
                unsigned word;
                std::memcpy(&word, &value, sizeof word);
                word = _byteswap_ulong(word);
                std::memcpy(main_pixels + offset, &word, sizeof word);
                offset += sizeof word;
            }
        }
    }
    const r1_ce::Range overlap[]{local, local};
    const r1_ce::Range overflow[]{{1, 0xfffffff0, pixels}};
    constexpr unsigned boundary = 1u << 20;
    const std::uint8_t tail[]{1, 2, 3, 4, 5};
    const std::uint8_t changed[]{0xaa, 0xbb};
    const r1_ce::Range zeta{0, 0x140000, pixels};
    u8 fp[16]{};
    rsx_test_fp_mov_r0_col0(fp, RSX_TEST_FP_SWZ(2,1,0,3));
    const unsigned fp_offset = fp_short ? 0x10040 : 0x10ff0;
    const u8 narrow[]{0xff, 0xff, 0, 0, 0, 3, 0, 2};
    const u8 wide[]{0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 2};
    const std::span<const u8> index_bytes = be32 ? std::span<const u8>(wide) : std::span<const u8>(narrow);
    if (width) {
        std::memcpy(main_pixels + 96, main_pixels + 32, 32);
        std::memcpy(main_pixels + 32, main_pixels, 32);
    }
    const r1_ce::Range ranges[]{local, zeta, {1, fp_offset, fp}, {1, 0x40000, main_pixels},
                                {1, 0x90000, index_bytes},
                                {1, boundary - 3, tail}};
    r1_ce::OfflineMemory memory;
    if (memory.publish(overlap) || memory.publish(overflow) || !memory.publish(ranges)) return 2;
    const auto epoch = r1_ce_mapping_epoch();
    const r1_ce::DrawInputs inputs{0x1814, {1, fp_offset, 16}, {1, 0x40000, 96}, {0, 0x40000, sizeof pixels}};
    if (draw_snapshot) {
        const auto before = memory.acquire();
        auto indexed = inputs;
        indexed.method = 0x1824;
        if (before.select_draw(epoch, indexed).current()) return 53;
        indexed.indices = {1, 0x40100, 6};
        const auto selected = before.select_draw(epoch, indexed);
        if (!selected.current() || selected.copy(1, 0x40100, 6).size() != 6 ||
            !selected.copy(1, 0x40100, 7).empty() || before.select_draw(0, inputs).current() ||
            before.select_draw(epoch + 1, inputs).current()) return 47;
        for (auto member : {&r1_ce::DrawInputs::fragment, &r1_ce::DrawInputs::vertices,
                            &r1_ce::DrawInputs::surface, &r1_ce::DrawInputs::indices}) {
            auto bad = indexed;
            (bad.*member).offset = 0xfffffffcu;
            if (before.select_draw(epoch, bad).current()) return 48;
        }
        indexed.indices = {1, 0x4005f, 6};
        if (before.select_draw(epoch, indexed).current()) return 49;
        r1_ce_mapping_begin();
        const bool accepted = selected.current() || before.select_draw(epoch, inputs).current();
        r1_ce_mapping_end();
        if (accepted || selected.current() || !memory.publish(ranges) ||
            memory.acquire().select_draw(epoch, inputs).current()) return 50;
    }
    const auto original = memory.acquire();
    const auto capture_epoch = r1_ce_mapping_epoch();
    const auto pending_draw = draw_snapshot ? original.select_draw(capture_epoch, inputs) : r1_ce::Snapshot{};
    if (draw_snapshot && !pending_draw.current()) return 51;
    if (original.copy(1, boundary - 1, 3) != std::vector<std::uint8_t>{3, 4, 5} ||
        !original.copy(1, boundary - 4, 2).empty() || !original.copy(1, boundary + 1, 2).empty() ||
        !original.copy(0, boundary, 2).empty() || memory.write(1, boundary + 1, changed) ||
        !original.current()) return 29;
    bool written = false;
    std::thread overwrite([&] { written = memory.write(1, boundary, changed); });
    overwrite.join();
    const auto updated = memory.acquire();
    if (!written || original.current() || !original.copy(1, boundary, 2).empty() ||
        r1_ce::start(256, 256, "stale", original) ||
        updated.copy(1, boundary - 1, 3) != std::vector<std::uint8_t>{3, 0xaa, 0xbb}) return 30;
    r1_fifo_trace observed{};
    const auto snapshot = draw_snapshot ? capture_triangle(memory, width, paired, ranges, observed) : updated;
    const unsigned vertex_bytes = width ? 128 : 96;
    if (width && (snapshot.copy(1, 0x90000 + width, 3 * width) !=
                  std::vector<u8>(index_bytes.begin() + width, index_bytes.end()) ||
                  !snapshot.copy(1, 0x90000, width).empty() ||
                  !snapshot.copy(1, 0x90000 + width, 3 * width + 1).empty())) return 57;
    if (draw_snapshot && (pending_draw.current() || original.select_draw(capture_epoch, inputs).current() ||
        !snapshot.current() || !snapshot.copy(1, 0x40000, vertex_bytes + 1).empty() ||
        !snapshot.copy(1, boundary, 1).empty() || !snapshot.copy(0, zeta.offset, 1).empty())) return 52;
    if (draw_snapshot) std::puts("R1 draw snapshot: pinned at DRAW; identical republish/write, changed draw, stale walk and stalled cursor rejected");
    std::puts("R1 CE: partial page bounded and same-address overwrite revoked old snapshot");
    if (!r1_ce::start(256, 256, "R1", snapshot)) return 3;
    struct Cleanup {
        ~Cleanup() { r1_ce::stop(); }
    } cleanup;
    if (r1_ce::window() || r1_ce::present(0) || r1_ce::present(8)) return 4;
    const auto surface = r1_ce::borrow(0, local.offset, sizeof pixels);
    const auto main_span = r1_ce::borrow(1, local.offset, draw_snapshot ? vertex_bytes : sizeof pixels);
    const auto interior = r1_ce::borrow(0, local.offset + 4, sizeof pixels - 4);
    if (!surface || !main_span || !interior || r1_ce::borrow(0, local.offset, 0) ||
        r1_ce::borrow(0, local.offset + 1, sizeof pixels) || r1_ce::borrow(2, local.offset, 4) ||
        r1_ce::borrow(1, 0xfffffff0, 32) || r1_ce::invalidate_destination({})) return 16;
    bool rejected = false;
    std::thread other([&] {
        rejected = !r1_ce::start(256, 256, "other", snapshot) && !r1_ce::flush() &&
                   !r1_ce::invalidate_destination(surface) && !r1_ce::stop();
    });
    other.join();
    if (!rejected) return 5;

    const auto module = GetModuleHandleW(L"chimera_ce.dll");
    if (!module) return 6;
    const auto center = reinterpret_cast<decltype(&chimera_ce_readback_center)>(
        GetProcAddress(module, "chimera_ce_readback_center"));
    const auto draws = reinterpret_cast<decltype(&chimera_ce_guest_draws)>(
        GetProcAddress(module, "chimera_ce_guest_draws"));
    if (!center || !draws) return 7;
    if (draw_snapshot) {
        const auto* s = observed.surface[1].words;
        if (!r1_ce::display(0, s[4], s[3], s[0] >> 16, s[1] >> 16)) return 54;
        for (unsigned i = 0; i < observed.count; ++i) {
            const auto& record = observed.records[i];
            const auto method = record.word & 0x1ffcu;
            const auto count = record.word >> 18;
            for (unsigned j = 0; j < count; ++j) {
                const auto v = i == 1 ? s[j] : i == 3 ? observed.vp[i].words[j] :
                               j == 1 ? record.second_payload : record.payload;
                if (!r1_ce::graphics_method(method + 4 * j, v)) return 55;
            }
        }
        if (!r1_ce::present(0) || !r1_ce::flush() || draws() != 1 || center() != 0xff0000ff) return 56;
        std::printf("R1 derived spans: %u packets, 16 FP + %u vertex + %u index bytes, one blue guest draw\n",
                    observed.count, vertex_bytes, 3 * width);
        return 0;
    }
    constexpr unsigned linear_argb = 0x108;
    const auto configure = [&] {
        return r1_ce::graphics_method(0x208, linear_argb) &&
               r1_ce::display(0, local.offset, 1024, 256, 256) &&
               r1_ce::graphics_method(0x194, 0xfeed0000) &&
               r1_ce::graphics_method(0x200, 256u << 16) &&
               r1_ce::graphics_method(0x204, 256u << 16) &&
               r1_ce::graphics_method(0x20c, 1024) &&
               r1_ce::graphics_method(0x210, local.offset);
    };
    if (!configure()) return 8;
    if (missing_flush || missing_present || fp_edge) {
        if (!r1_ce::graphics_method(0x1d90, 0xff336699) ||
            !r1_ce::graphics_method(0x1d94, 0xf0) || !r1_ce::flush()) return 40;
        if (fp_edge) {
            u8 vp[32];
            rsx_test_vp_mov_out(vp, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);
            rsx_test_vp_mov_out(vp + 16, 3, RSX_TEST_VP_SWZ_IDENT, 1, 1);
            if (!r1_ce::graphics_method(0x1e9c, 0)) return 43;
            for (unsigned i = 0; i < sizeof vp; i += 4) {
                unsigned word;
                std::memcpy(&word, vp + i, sizeof word);
                if (!r1_ce::graphics_method(0xb80 + i, word)) return 44;
            }
            if (!r1_ce::graphics_method(0x1ea0, 0) || !r1_ce::graphics_method(0x08e4, fp_offset | 2) ||
                !r1_ce::graphics_method(0x1d60, 0x40)) return 45;
        }
        const unsigned methods[][2] = {
            {0x0324, 0x01010101}, {0x1680, 0x80040000}, {0x1740, 0x2042},
            {0x168c, 0x80040010}, {0x174c, 0x2042},
            {0x1808, 5}, {0x1814, 2u << 24}
        };
        for (const auto& method : methods)
            if (!r1_ce::graphics_method(method[0], method[1])) return 41;
        const bool end_check = GetProcAddress(module, "chimera_ce_draws_valid") != nullptr;
        const bool recorded = r1_ce::graphics_method(0x1808, 0);
        if (recorded != (fp_edge || !end_check)) return 58;
        if (!recorded && r1_ce::borrow(0, local.offset, sizeof pixels)) return 59;
        const bool completed = missing_flush ? r1_ce::flush() : r1_ce::present(0);
        if (fp_edge) {
            if (!completed || !r1_ce::flush() || draws() != 1 || center() != 0xff0000ff) return 46;
            std::printf("R1 FP 16 bytes at %08x: one blue guest draw\n", fp_offset);
            return 0;
        }
        std::printf("R1 missing programs: end_check=%d recorded=%d %s=%d guest=%u\n",
                    end_check, recorded, missing_flush ? "flush" : "present", completed, draws());
        if (completed || draws() || r1_ce::flush() || r1_ce::present(0) ||
            r1_ce::graphics_method(0x1d94, 0xf0)) return 42;
        return 0;
    }
    for (unsigned color : {0xff336699u, 0xffcc8844u}) {
        if (!r1_ce::graphics_method(0x1d90, color) || !r1_ce::graphics_method(0x1d94, 0xf0) ||
            !r1_ce::present(0) || !r1_ce::flush()) return 9;
        const unsigned pixel = center();
        std::printf("R1 CE clear=%08x pixel=%08x\n", color, pixel);
        if (pixel != color || draws()) return 10;
        if (!r1_ce::stage_local_argb(interior, 1024, 0, 0, 2, 2).empty() ||
            !r1_ce::stage_local_argb(main_span, 1024, 0, 0, 2, 2).empty() ||
            !r1_ce::stage_local_argb(surface, 2048, 0, 0, 2, 2).empty() ||
            !r1_ce::stage_local_argb(surface, 1024, 255, 254, 2, 2).empty() ||
            !r1_ce::stage_local_argb(surface, 1024, 0, ~0u, 2, 2).empty()) return 13;
        const auto bytes = r1_ce::stage_local_argb(surface, 1024, 254, 254, 2, 2).take();
        if (bytes.size() != 16) return 14;
        for (unsigned i = 0; i < bytes.size(); ++i)
            if (bytes[i] != ((color >> (24 - 8 * (i % 4))) & 255)) return 15;
        std::printf("guest ARGB %08x: 2x2 exact, invalid base/pitch/bounds rejected\n", color);
    }
    if (probe_depth) {
        using Probe = int (*)(unsigned, unsigned, unsigned, unsigned, float*, std::uint8_t*, unsigned);
        const auto probe = reinterpret_cast<Probe>(GetProcAddress(module, "chimera_ce_probe_clear_rect"));
        if (!probe || !r1_ce::borrow(0, zeta.offset, sizeof pixels) ||
            !r1_ce::graphics_method(0x208, 0x148) || !r1_ce::graphics_method(0x198, 0xfeed0000) ||
            !r1_ce::graphics_method(0x22c, 1024) || !r1_ce::graphics_method(0x214, zeta.offset) ||
            !r1_ce::graphics_method(0x1d8c, 0x1234565a) || !r1_ce::graphics_method(0x1d94, 3)) return 34;
        float depth[16]{};
        std::uint8_t stencil[16]{};
        if (probe(251, 253, 5, 3, depth, stencil, 14)) return 35;
        for (unsigned i = 0; i < 16; ++i)
            if (depth[i] != 0 || stencil[i]) return 36;
        if (!probe(251, 253, 5, 3, depth, stencil, 15)) return 37;
        for (unsigned i = 0; i < 15; ++i)
            if (depth[i] != 0x123456 / 16777215.0f || stencil[i] != 0x5a) return 38;
        if (depth[15] != 0 || stencil[15] || probe(251, 253, 5, 3, depth, stencil, 15)) return 39;
        std::puts("PASS: Z24S8 5x3 edge 123456/5a, capacity 14 rejected untouched, 15 exact, repeat denied");
    }
    // Reuse the same base and tight pitch: neither proves single-sample storage.
    for (unsigned aa : {3u, 4u, 5u}) {
        if (!r1_ce::graphics_method(0x208, linear_argb | (aa << 12)) ||
            !r1_ce::graphics_method(0x1d90, 0xffabcdef) ||
            !r1_ce::graphics_method(0x1d94, 0xf0) || !r1_ce::flush()) return 22;
        if (!r1_ce::stage_local_argb(surface, 1024, 0, 0, 1, 1).empty()) return 23;
    }
    if (!r1_ce::graphics_method(0x208, linear_argb) ||
        !r1_ce::graphics_method(0x1d94, 0xf0) || !r1_ce::flush() ||
        !r1_ce::stage_local_argb(surface, 1024, 0, 0, 1, 1).empty()) return 24;
    std::puts("R1 CE: mixed surface denied through guest AA 3/4/5 and return to 1x");
    if (r1_ce::display(0, local.offset, 0, 256, 256) || r1_ce::present(0)) return 11;
    auto bad = interior;
    ++bad.size;
    if (r1_ce::invalidate_destination(bad) || !r1_ce::invalidate_destination(interior) ||
        r1_ce::invalidate_destination(surface) || r1_ce::borrow(1, local.offset, 4) ||
        r1_ce::graphics_method(0x1d94, 0xf0) || r1_ce::present(0) ||
        !r1_ce::stage_local_argb(surface, 1024, 0, 0, 1, 1).empty()) return 17;
    if (!r1_ce::stop() || r1_ce::pump() || r1_ce::flush() || r1_ce::stop()) return 12;
    static const std::uint8_t replacement[sizeof pixels]{1};
    const r1_ce::Range remap[]{{0, local.offset, replacement}, {1, local.offset, pixels}};
    constexpr unsigned ea = 0x200000, page = 0x100000;
    if (cellGcmMapEaIoAddress(ea, 0, page) != 0) return 25;
    if (snapshot.current() || memory.write(1, boundary, changed) || !memory.publish(remap) ||
        !r1_ce::start(256, 256, "R1 remap", memory.acquire())) return 18;
    const auto fresh = r1_ce::borrow(0, local.offset, sizeof replacement);
    if (!fresh || fresh.generation == surface.generation || r1_ce::present(0) ||
        r1_ce::invalidate_destination(main_span) ||
        !r1_ce::stage_local_argb(fresh, 1024, 0, 0, 1, 1).empty()) return 19;
    if (!configure() || !r1_ce::graphics_method(0x1d90, 0xff123456) ||
        !r1_ce::graphics_method(0x1d94, 0xf0) || !r1_ce::present(0) || !r1_ce::flush()) return 20;
    if (!r1_ce::stage_local_argb(surface, 1024, 0, 0, 1, 1).empty() ||
        r1_ce::invalidate_destination(interior) ||
        r1_ce::stage_local_argb(fresh, 1024, 0, 0, 1, 1).take() !=
            std::vector<std::uint8_t>{0xff, 0x12, 0x34, 0x56}) return 21;
    std::puts("R1 CE re-init: stale local + same-backing main rejected; fresh ARGB ff123456");
    auto pending = r1_ce::stage_local_argb(fresh, 1024, 0, 0, 1, 1);
    const auto before = r1_ce_mapping_epoch();
    if (!before || cellGcmMapEaIoAddress(ea, 0, page) == 0 ||
        cellGcmUnmapIoAddress(page) == 0 || before != r1_ce_mapping_epoch() || pending.empty()) return 26;
    bool remapped = false;
    std::thread writer([&] {
        remapped = cellGcmUnmapIoAddress(0) == 0 && r1_ce_mapping_epoch() != before &&
                   cellGcmMapEaIoAddress(ea, 0, page) == 0;
    });
    writer.join();
    if (!remapped || !pending.take().empty() || r1_ce::borrow(1, local.offset, 4) ||
        !r1_ce::stage_local_argb(fresh, 1024, 0, 0, 1, 1).empty() ||
        r1_ce::present(0) || !r1_ce::stop()) return 27;
    const auto after = r1_ce_mapping_epoch();
    if (!after || cellGcmUnmapEaIoAddress(ea) != 0 || after == r1_ce_mapping_epoch()) return 28;
    std::puts("R1 CE: rejected maps preserved staging; IO unmap + identical remap revoked pending and new reads");
    if (memory.acquire().current() || !memory.publish(ranges) ||
        !r1_ce::start(256, 256, "R1 overwrite", memory.acquire()) || !configure() ||
        !r1_ce::graphics_method(0x1d90, 0xffabcdef) || !r1_ce::graphics_method(0x1d94, 0xf0) ||
        !r1_ce::present(0) || !r1_ce::flush()) return 31;
    const auto current = r1_ce::borrow(0, local.offset, sizeof pixels);
    auto staged = r1_ce::stage_local_argb(current, 1024, 0, 0, 1, 1);
    if (staged.empty() || !memory.write(0, local.offset, changed) || !staged.take().empty() ||
        r1_ce::borrow(0, local.offset, 4) || !r1_ce::stop() ||
        memory.acquire().copy(0, local.offset, 2) != std::vector<std::uint8_t>{0xaa, 0xbb}) return 32;
    std::puts("R1 CE: same-address write revoked pending ARGB without a GCM remap");
    return 0;
}
