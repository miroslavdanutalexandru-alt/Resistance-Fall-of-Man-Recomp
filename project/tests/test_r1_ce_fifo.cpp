#include "r1_ce_consumer.h"
#include "r1_ce_fifo.h"
#include "r1_ce_mapping.h"
#include "cellGcmSys.h"
#include "rsx_commands.h"
#include "rsx_test_programs.h"
#include "../../ps3recomp/runtime/spu/spu_raw_proxy.h"
#include <chimera_ce.h>
#include <windows.h>
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>

using Bytes = std::vector<std::uint8_t>;
static void emit(Bytes& out, unsigned v)
{
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(u8(v >> shift));
}

int main(int argc, char** argv)
{
    const bool promote = argc == 2 && !std::strcmp(argv[1], "--promote");
    const bool cached = promote || (argc == 2 && !std::strcmp(argv[1], "--cached"));
    if (argc != 1 && !cached) return 41;
    if (cached && (_putenv_s("RSX_VCACHE", "1") ||
                   _putenv_s("RSX_VCACHE_GPU_MIN", promote ? "65536" : "1") ||
                   _putenv_s("RSX_VCACHE_SECOND", "0") ||
                   _putenv_s("RSX_VCACHE_PROMOTE", promote ? "1" : "0") ||
                   _putenv_s("RSX_VCACHE_CHECK", ""))) return 42;
    if (promote) std::puts("R1 CPU-to-GPU promotion: GPU_MIN=65536 SECOND=0 PROMOTE=1");
    if (_putenv_s("PS3RECOMP_VULKAN_HEADLESS", "1")) return 1;
    Bytes vertices, fp(0x10000), surface(256 * 1024), fifo;
    const float xy[][2]{{-1,-1}, {1,-1}, {0,1}};
    for (const auto& p : xy)
        for (float v : {p[0], p[1], 0.5f, 1.f, 1.f, 0.f, 0.f, 1.f})
            emit(vertices, std::bit_cast<unsigned>(v));
    u8 vp[32];
    rsx_test_vp_mov_out(vp, 0, RSX_TEST_VP_SWZ_IDENT, 0, 0);
    rsx_test_vp_mov_out(vp + 16, 3, RSX_TEST_VP_SWZ_IDENT, 1, 1);
    rsx_test_fp_mov_r0_col0(fp.data(), RSX_TEST_FP_SWZ(2,1,0,3));
    constexpr unsigned page = 1u << 20, get = page - 16, first = 2 * page, second = 5 * page;
    std::vector<r1_ce::PacketRecord> packets;
    auto header = [&](unsigned m, unsigned count) {
        const unsigned h = m | (count << 18);
        packets.push_back({get + unsigned(fifo.size()), h});
        emit(fifo, h);
    };
    auto packet = [&](unsigned m, std::initializer_list<unsigned> args) {
        header(m, unsigned(args.size()));
        for (unsigned v : args) emit(fifo, v);
    };
    packet(0x194, {0xfeed0000});
    packet(0x200, {256u << 16, 256u << 16, 0x148, 1024, 0x40000});
    packet(0x1d90, {0xff336699, 0xf0});
    packet(0x1e9c, {0});
    header(0xb80, 8);
    for (unsigned i = 0; i < sizeof vp; i += 4) {
        unsigned v;
        std::memcpy(&v, vp + i, 4);
        emit(fifo, v);
    }
    packet(0x1ea0, {0});
    packet(0x8e4, {0x10002});
    packet(0x1d60, {0x40});
    packet(0x324, {0x01010101});
    packet(0x1680, {0x80001000});
    packet(0x1740, {0x2042});
    packet(0x168c, {0x80001010});
    packet(0x174c, {0x2042});
    const auto setup_size = fifo.size();
    packet(0x1808, {5});
    packet(0x1814, {2u << 24});
    packet(0x1808, {0});
    constexpr unsigned base = 0x40000, ea = 0x1000, lsa = 0x2000;
    Bytes guest(base + SPU_RAW_STRIDE, 0xa5);
    auto* window = guest.data() + base;
    auto* vertex = guest.data() + ea;
    std::memcpy(vertex, vertices.data(), vertices.size());
    unsigned lo[8]{}, hi[8]{};
    int runs = 0;
    auto proxy = [&](unsigned cmd, unsigned offset, unsigned size, unsigned destination = 0x1000) {
        auto reg = [&](unsigned addr, unsigned value) {
            value = _byteswap_ulong(value);
            std::memcpy(window + addr, &value, 4);
        };
        reg(SPU_RAW_MFC_LSA, offset);
        reg(SPU_RAW_MFC_EAH, 0);
        reg(SPU_RAW_MFC_EAL, destination);
        reg(SPU_RAW_MFC_SIZE_TAG, size << 16);
        reg(SPU_RAW_MFC_CLASS_CMD, cmd);
        spu_raw_proxy(guest.data(), base, cmd, lo, hi, &runs, 0, 0);
        return spu_proxy_word(window + SPU_RAW_MFC_CLASS_CMD) == 0;
    };
    // Split the surface packet after its first argument. The next contiguous
    // EA page is poison, not the page bound to the next IO offset.
    const unsigned put = get + unsigned(fifo.size());
    Bytes mapped(second + fifo.size() - 16, 0xa5);
    std::memcpy(mapped.data() + first + get, fifo.data(), 16);
    std::memcpy(mapped.data() + second, fifo.data() + 16, fifo.size() - 16);
    if (cellGcmMapEaIoAddress(first, 0, page) || cellGcmMapEaIoAddress(second, page, page)) return 23;
    using r1_ce::acquire_offline_fifo;
    auto stale = acquire_offline_fifo(mapped, get, put);
    if (stale.bytes != fifo || cellGcmUnmapIoAddress(page) ||
        !acquire_offline_fifo(mapped, get, put).bytes.empty() ||
        cellGcmMapEaIoAddress(second, page, page)) return 24;
    const auto capture_epoch = r1_ce_mapping_epoch();
    auto acquired = acquire_offline_fifo(mapped, get, put);
    if (acquired.bytes != fifo || !acquire_offline_fifo(mapped, get, put - 4).bytes.empty() ||
        !acquire_offline_fifo(mapped, get, put - 1).bytes.empty() ||
        !acquire_offline_fifo(mapped, put, get).bytes.empty() ||
        !acquire_offline_fifo(std::span(mapped).first(mapped.size() - 1), get, put).bytes.empty()) return 25;
    // Keep all raw bytes valid while removing or corrupting only the evidence
    // of where the producer started each packet, including the repeated END.
    if (!acquired.matches_capture(capture_epoch, packets) ||
        acquired.matches_capture(stale.epoch, packets) ||
        acquired.matches_capture(capture_epoch, {}) ||
        acquired.matches_capture(capture_epoch, std::span(packets).first(packets.size() - 1))) return 36;
    auto records = packets;
    records[1].io += 4;
    if (acquired.matches_capture(capture_epoch, records)) return 37;
    records = packets;
    records[1].header ^= 0x40000000u;
    if (acquired.matches_capture(capture_epoch, records)) return 38;
    records = packets;
    records.push_back({put, packets.front().header});
    if (acquired.matches_capture(capture_epoch, records)) return 39;
    auto truncated = acquired;
    truncated.bytes.resize(packets[2].io - get - 4);
    if (truncated.matches_capture(capture_epoch, packets)) return 40;
    std::puts("PASS: producer IO/header trace required, stale and incomplete packet evidence rejected");
    const r1_ce::Range ranges[]{{0, 0x40000, surface}, {1, ea, {vertex, vertices.size()}},
                                 {1, 0x10000, fp}, {1, 0x20000, fifo}};
    r1_ce::OfflineMemory memory;
    if (!memory.publish(ranges)) return 2;
    const auto snapshot = memory.acquire();
    const auto& stream = acquired.bytes;
    const auto trusted_setup = std::span(fifo).first(setup_size);
    const unsigned draw_io = get + unsigned(setup_size);
    if (!acquired.validate_triangle(snapshot, draw_io, trusted_setup, fp) ||
        stale.validate_triangle(snapshot, draw_io, trusted_setup, fp) ||
        acquired.validate_triangle(snapshot, draw_io + 4, trusted_setup, fp) ||
        acquired.validate_triangle(snapshot, draw_io - 4, trusted_setup, fp) ||
        acquire_offline_fifo(mapped, draw_io, put).validate_triangle(snapshot, draw_io, trusted_setup, fp) ||
        acquire_offline_fifo(mapped, get, put - 8).validate_triangle(snapshot, draw_io, trusted_setup, fp))
        return 32;
    r1_ce::OfflineMemory incomplete;
    if (!incomplete.publish(ranges)) return 35;
    const auto revoked = incomplete.acquire();
    const u8 changed_fp[]{u8(fp.front() ^ 1)};
    if (!incomplete.write(1, 0x10000, changed_fp) ||
        acquired.validate_triangle(revoked, draw_io, trusted_setup, fp) ||
        acquired.validate_triangle(incomplete.acquire(), draw_io, trusted_setup, fp)) return 35;
    for (unsigned i = 0; i < 4; ++i) {
        auto short_ranges = std::vector<r1_ce::Range>(std::begin(ranges), std::end(ranges));
        auto& data = short_ranges[i].bytes;
        data = data.first(data.size() - 1);
        if (!incomplete.publish(short_ranges) ||
            acquired.validate_triangle(incomplete.acquire(), draw_io, trusted_setup, fp)) return 33;
    }
    // Mutate both copies so equality alone cannot pass malformed captures.
    for (auto [offset, value] : std::initializer_list<std::pair<unsigned, unsigned>>{
             {4, 0xfeed0001}, {unsigned(setup_size), 0x81808},
             {unsigned(setup_size) + 8, 0x4006c}, {unsigned(setup_size) + 8, 0x41d74},
             {unsigned(setup_size) + 12, 0x02000780}, {unsigned(setup_size) + 20, 5}}) {
        auto candidate = acquired;
        Bytes replacement;
        emit(replacement, value);
        std::copy(replacement.begin(), replacement.end(), candidate.bytes.begin() + offset);
        const r1_ce::Range altered[]{ranges[0], ranges[1], ranges[2], {1, 0x20000, candidate.bytes}};
        if (!incomplete.publish(altered) ||
            candidate.validate_triangle(incomplete.acquire(), draw_io, trusted_setup, fp)) return 34;
    }
    std::puts("PASS: raw triangle setup, packet boundaries, label exclusion and snapshot ranges");
    if (!r1_ce::start(256, 256, "R1 FIFO", snapshot)) return 3;
    struct Cleanup { ~Cleanup() { r1_ce::stop(); } } cleanup;
    const auto draws = [] {
        const auto get = reinterpret_cast<decltype(&chimera_ce_guest_draws)>(
            GetProcAddress(GetModuleHandleW(L"chimera_ce.dll"), "chimera_ce_guest_draws"));
        return get ? get() : ~0u;
    };
    if (draws() || r1_ce::window() || !r1_ce::display(0, 0x40000, 1024, 256, 256)) return 4;
    for (unsigned bad : {0x1800u, 0x2064u, 0x20000000u, 0x1d70u}) {
        auto invalid = stream;
        emit(invalid, bad | (1u << 18));
        emit(invalid, 0);
        if (r1_ce::replay_offline_fifo(invalid, 0) || draws()) return 5;
    }
    if (r1_ce::replay_offline_fifo(std::span(stream).first(stream.size() - 4), 0) || draws()) return 6;
    using r1_ce::OfflineControl;
    auto registers = [](unsigned producer, unsigned consumer) {
        OfflineControl c;
        Bytes words;
        for (unsigned v : {producer, consumer, 0x12345678u}) emit(words, v);
        std::memcpy(c.bytes, words.data(), sizeof c.bytes);
        return c;
    };
    auto matches = [&](const OfflineControl& c, unsigned producer, unsigned consumer, unsigned stores) {
        const auto expected = registers(producer, consumer);
        return c.stores == stores && !std::memcmp(c.bytes, expected.bytes, sizeof c.bytes);
    };
    auto control = registers(put, get);
    // Complete packets can still leave an unfinished or invalid draw clause.
    for (unsigned cut : {8u, 16u}) {
        auto partial = acquire_offline_fifo(mapped, get, put - cut);
        if (!partial.bytes.empty() || partial.consume(control, 0) ||
            !matches(control, put, get, 0) || draws()) return 45;
    }
    if (!acquire_offline_fifo(mapped, draw_io + 8, put).bytes.empty() ||
        !acquire_offline_fifo(mapped, draw_io + 16, put).bytes.empty()) return 46;
    if (stale.replay(0) || stale.consume(control, 0) ||
        acquire_offline_fifo(mapped, get, get).consume(control, 0) ||
        acquire_offline_fifo(mapped, get, put - 4).consume(control, 0) ||
        !acquire_offline_fifo(mapped, get + 4, put).bytes.empty() ||
        !matches(control, put, get, 0) || draws()) return 26;
    auto moved = registers(put, get + 4);
    auto short_put = registers(put - 4, get);
    if (acquired.consume(moved, 0) || !matches(moved, put, get + 4, 0) ||
        acquired.consume(short_put, 0) || !matches(short_put, put - 4, get, 0) || draws()) return 28;
    // Dispatch just the first setup method, then reject unregistered scanout 1.
    auto setup = acquire_offline_fifo(mapped, get, get + 8);
    if (setup.bytes.size() != 8 || setup.consume(control, 1) || setup.consume(control, 0) ||
        !matches(control, put, get, 0) || draws()) return 29;
    auto revoked_fifo = acquire_offline_fifo(mapped, get, put);
    static auto* writer = &memory;
    const auto revoke = [](OfflineControl&) {
        const u8 byte[]{0};
        if (!writer->write(1, 0x10000, byte)) std::abort();
    };
    if (revoked_fifo.consume(control, 0, revoke) || r1_ce::active_generation() ||
        !matches(control, put, get, 0) || draws() != 1 || !r1_ce::stop()) return 48;
    std::puts("PASS: snapshot revoked after flush without a map change, no GET publication");
    if (!memory.publish(ranges) || !r1_ce::start(256, 256, "R1 fresh GET", memory.acquire()) ||
        !r1_ce::display(0, 0x40000, 1024, 256, 256)) return 47;
    if (!acquired.consume(control, 0, [](OfflineControl& c) { c.bytes[3] += 8; }) ||
        !matches(control, put + 8, put, 1) || acquired.consume(control, 0) ||
        !matches(control, put + 8, put, 1)) return 7;
    auto reset = registers(put, get);
    if (acquired.consume(reset, 0) || !matches(reset, put, get, 0)) return 30;
    std::printf("PASS: one BE GET=%08x, newer PUT=%08x and REF preserved\n", put, put + 8);
    std::printf("PASS: mapped GET/PUT split 16+%zu, short/unmapped/stale slices rejected\n", stream.size() - 16);
    const auto target = r1_ce::borrow(0, 0x40000, unsigned(surface.size()));
    auto pixel = [&](unsigned x, unsigned y) {
        return r1_ce::stage_local_argb(target, 1024, x, y, 1, 1).take();
    };
    const auto center = pixel(128, 128), corner = pixel(0, 128);
    std::printf("R1 FIFO: %zu bytes, guest draws=%u\n", stream.size(), draws());
    if (draws() != 1 || center != Bytes{0xff,0,0,0xff} || corner != Bytes{0xff,0x33,0x66,0x99}) return 8;
    std::puts("PASS: guest VP/FP red -> blue, untouched background ff336699, presented and retired");
    auto preserved = r1_ce::stage_local_argb(target, 1024, 128, 128, 1, 1);
    if (!proxy(0x40, lsa, 96) || runs != 1 || lo[0] != lsa || hi[0] != lsa + 96 ||
        std::memcmp(window + lsa, vertices.data(), 96) || !proxy(0x20, lsa, 0) ||
        std::memcmp(vertex, vertices.data(), 96) || preserved.take() != center) return 9;
    std::puts("PASS: raw GET and zero PUT preserved staged blue");
    for (unsigned pass = 0; pass < 3; ++pass) {
        const auto old = memory.acquire();
        auto pending = r1_ce::stage_local_argb(r1_ce::borrow(0, 0x40000, unsigned(surface.size())),
                                               1024, 128, 128, 1, 1);
        if (!old.current() || pending.empty()) return 10;
        if (pass == 1) {
            for (unsigned i = 0; i < 96; i += 32)
                std::swap_ranges(vertices.begin() + i + 16, vertices.begin() + i + 20, vertices.begin() + i + 20);
            std::memcpy(window + lsa, vertices.data(), 96);
        }
        if (pass == 2) {
            std::memset(window + SPU_RAW_PROB_OFF - 16, 0x76, 16);
            std::memset(vertices.data(), 0x76, 16);
        }
        if (!proxy(0x20, pass == 2 ? SPU_RAW_PROB_OFF - 16 : lsa, pass == 2 ? 32 : 96) ||
            std::memcmp(vertex, vertices.data(), 96) || vertex[-1] != 0xa5 || vertex[96] != 0xa5) return 11;
        if (old.current() || acquired.validate_triangle(old, draw_io, trusted_setup, fp) ||
            !pending.take().empty() || r1_ce::borrow(1, ea, 96) ||
            acquired.replay(0) || r1_ce::replay_offline_fifo(stream, 0) || draws() != 1) return 12;
        if (!r1_ce::stop()) return 13;
        if (pass == 2) break;
        auto refreshed = acquire_offline_fifo(mapped, get, put);
        if (refreshed.bytes != stream || !memory.publish(ranges) ||
            !r1_ce::start(256, 256, "R1 republish", memory.acquire()) ||
            !r1_ce::display(0, 0x40000, 1024, 256, 256)) return 14;
        if (!pass) {
            auto changed = registers(put, get);
            if (refreshed.consume(changed, 0, [](OfflineControl& c) { c.bytes[7] += 4; }) ||
                !matches(changed, put, get + 4, 0) || draws() != 1) return 31;
            std::puts("PASS: GET changed after flush, no publication");
        } else if (!refreshed.replay(0)) return 14;
        const auto fresh = r1_ce::borrow(0, 0x40000, unsigned(surface.size()));
        const auto expected = pass ? Bytes{0xff,0,0xff,0} : center;
        if (r1_ce::stage_local_argb(fresh, 1024, 128, 128, 1, 1).take() != expected ||
            r1_ce::stage_local_argb(fresh, 1024, 0, 128, 1, 1).take() != corner) return 15;
        std::printf("PASS: raw PUT revoked old draw; republished %s\n", pass ? "green" : "blue");
    }
    std::puts("PASS: 32-byte proxy PUT at LS tail copied only 16 bytes");
    if (cellGcmUnmapIoAddress(page) || cellGcmUnmapIoAddress(0)) return 27;

    // Two coincident triangles. Only the index stream changes between draws.
    Bytes mesh;
    for (float red : {1.f, 0.f})
        for (const auto& p : xy)
            for (float v : {p[0], p[1], 0.5f, 1.f, red, 1.f - red, 0.f, 1.f})
                emit(mesh, std::bit_cast<unsigned>(v));
    constexpr unsigned index_ea = 0x3000;
    auto* indices = guest.data() + index_ea;
    for (unsigned width : {2u, 4u}) {
        const unsigned size = 4 * width;
        auto encode = [&](unsigned first) {
            Bytes out(width, 0xff); // Poison element zero: the draw starts at element one.
            for (unsigned i : {first + 1, first + 2, first}) {
                if (width == 2) { out.push_back(0); out.push_back(u8(i)); }
                else emit(out, i);
            }
            return out;
        };
        const auto green = encode(3), blue = encode(0);
        std::memcpy(indices, green.data(), size);
        fifo.resize(setup_size);
        packet(NV4097_SET_INDEX_ARRAY_ADDRESS, {index_ea, width == 2 ? 0x11u : 0x01u});
        packet(0x1808, {5});
        packet(NV4097_DRAW_INDEX_ARRAY, {(2u << 24) | 1u});
        packet(0x1808, {0});
        const r1_ce::Range indexed[]{{0, 0x40000, surface}, {1, ea, mesh},
                                      {1, index_ea, {indices, size}}, {1, 0x10000, fp}, {1, 0x20000, fifo}};
        for (unsigned pass = 0; pass < 3; ++pass) {
            if (!memory.publish(indexed)) return 16;
            const auto image = memory.acquire();
            const auto commands = image.copy(1, 0x20000, unsigned(fifo.size()));
            if (commands != fifo || !r1_ce::start(256, 256, "R1 indexed", image) ||
                !r1_ce::display(0, 0x40000, 1024, 256, 256) ||
                !r1_ce::replay_offline_fifo(commands, 0) || draws() != 1) return 17;
            const auto hits = reinterpret_cast<unsigned (*)(void)>(
                GetProcAddress(GetModuleHandleW(L"chimera_ce.dll"), "chimera_ce_cached_draws"));
            if (cached) {
                if (!hits || hits() != 0 || !r1_ce::replay_offline_fifo(commands, 0)) return 43;
                // Guest draws describe the last present; cached draws accumulate across presents.
                std::printf("R1 cached BE%u pass=%u last_draws=%u hits=%u\n", width * 8, pass, draws(), hits());
                if (draws() != 1 || hits() != 1) return 44;
            }
            const auto rt = r1_ce::borrow(0, 0x40000, unsigned(surface.size()));
            const auto expected = pass == 2 ? center : Bytes{0xff,0,0xff,0};
            if (r1_ce::stage_local_argb(rt, 1024, 128, 128, 1, 1).take() != expected ||
                r1_ce::stage_local_argb(rt, 1024, 0, 128, 1, 1).take() != corner) return 18;
            if (pass != 2) {
                auto held = r1_ce::stage_local_argb(rt, 1024, 128, 128, 1, 1);
                if (!proxy(0x40, lsa, size, index_ea) || std::memcmp(window + lsa, green.data(), size) ||
                    !proxy(0x20, lsa, 0, index_ea) || held.take() != expected) return 19;
                auto pending = r1_ce::stage_local_argb(rt, 1024, 128, 128, 1, 1);
                const auto& next = pass ? blue : green;
                std::memcpy(window + lsa, next.data(), size);
                if (pending.empty() || !r1_ce::borrow(1, index_ea, size) ||
                    !proxy(0x20, lsa, size, index_ea) || std::memcmp(indices, next.data(), size) ||
                    indices[-1] != 0xa5 || indices[size] != 0xa5) return 20;
                if (image.current() || !pending.take().empty() || r1_ce::borrow(1, index_ea, size) ||
                    r1_ce::replay_offline_fifo(commands, 0) || draws() != 1 ||
                    (cached && hits() != 1)) return 21;
                if (cached) std::printf("PASS: BE%u %s PUT blocked stale replay, hits=%u\n",
                                        width * 8, pass ? "changed" : "same-byte", hits());
            }
            if (!r1_ce::stop()) return 22;
        }
        std::printf("PASS: BE%u indexed first=1, GET/empty preserved, identical/changed PUT revoked, green -> green -> blue\n",
                    width * 8);
    }
}
