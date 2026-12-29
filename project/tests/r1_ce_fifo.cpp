#ifndef R1_CE_OFFLINE_FIFO
#error This method sink must not be linked into the title runtime
#endif
#include "r1_ce_consumer.h"
#include "r1_ce_fifo.h"
#include "r1_ce_mapping.h"
// Keep the inline reader's callback distinct from the runtime's dispatcher.
#define rsx_process_method r1_ce_test_method
#include "rsx_commands.h"
#undef rsx_process_method
#include <algorithm>
#include <cstdlib>
#include <cstring>

extern "C" u32 gcm_io_offset_to_ea(u32);

namespace {
thread_local bool dispatching;
thread_local bool failed;

constexpr unsigned word(const u8* p)
{
    return (unsigned(p[0]) << 24) | (unsigned(p[1]) << 16) | (unsigned(p[2]) << 8) | p[3];
}

constexpr bool supported(unsigned m)
{
    if (m >= 0xb80 && m <= 0xb9c) return true;
    switch (m) {
    case 0x194: case 0x200: case 0x204: case 0x208: case 0x20c: case 0x210:
    case 0x324: case 0x8e4: case 0x1680: case 0x168c: case 0x1740: case 0x174c:
    case 0x1808: case 0x1814: case 0x1d60: case 0x1d90: case 0x1d94:
    case NV4097_SET_INDEX_ARRAY_ADDRESS: case NV4097_SET_INDEX_ARRAY_DMA: case NV4097_DRAW_INDEX_ARRAY:
    case 0x1e9c: case 0x1ea0:
        return true;
    default:
        return false;
    }
}
}

// The production quick walker ignores the method return value. Latch failures
// so no later word is dispatched after a failed guest read.
extern "C" int r1_ce_test_method(rsx_state*, u32 method, u32 value)
{
    if (!dispatching || failed) return -1;
    failed = !r1_ce::graphics_method(method, value);
    return failed ? -1 : 0;
}

namespace r1_ce {
static constexpr bool valid_slice(std::span<const std::uint8_t> bytes, bool setup_only = false)
{
    if (bytes.empty() || bytes.size() % 4) return false;
    bool open = false;
    unsigned draw = 0;
    // Only a contiguous subchannel-zero graphics slice. Reject the entire
    // buffer before dispatch on control flow, host methods or a short packet.
    for (auto rest = bytes; !rest.empty();) {
        const unsigned h = word(rest.data()), n = (h >> 18) & 0x7ff;
        if ((h & 0xa003e003u) || !n || n >= rest.size() / 4) return false;
        const unsigned first = h & 0x1ffc, step = (h & 0x40000000) ? 0 : 4;
        for (unsigned i = 0; i < n; ++i) {
            const unsigned method = first + i * step;
            if (!supported(method)) return false;
            if (method == 0x1808) {
                if (setup_only) return false;
                const unsigned primitive = word(rest.data() + 4 * (i + 1));
                if (primitive) {
                    if (open || primitive > RSX_PRIMITIVE_POLYGON) return false;
                    open = true;
                    draw = 0;
                } else {
                    if (!open || !draw) return false;
                    open = false;
                }
            } else if (method == 0x1814 || method == NV4097_DRAW_INDEX_ARRAY) {
                if (!open || (draw && draw != method)) return false;
                draw = method;
            } else if (open) return false;
        }
        rest = rest.subspan(4 * (n + 1));
    }
    return !open;
}

static_assert([] {
    constexpr u8 triangle[]{0,4,0x18,8, 0,0,0,5, 0,4,0x18,0x14, 2,0,0,0, 0,4,0x18,8, 0,0,0,0};
    const auto slice = std::span(triangle);
    constexpr u8 clear[]{0,8,0x1d,0x90, 0xff,0x33,0x66,0x99, 0,0,0,0xf0};
    return valid_slice(slice) && !valid_slice(slice.first(16)) && !valid_slice(slice.subspan(8)) &&
           !valid_slice(slice, true) && valid_slice(clear, true);
}());

OfflineFifo acquire_offline_fifo(std::span<const std::uint8_t> guest, unsigned get, unsigned put)
{
    constexpr unsigned page = 1u << 20;
    if ((get | put) & 3u || put <= get || put - get > page) return {};
    OfflineFifo result;
    result.begin_io = get;
    result.end_io = put;
    result.epoch = r1_ce_mapping_epoch();
    if (!result.epoch) return {};
    result.bytes.reserve(put - get);
    while (get < put) {
        const unsigned ea = gcm_io_offset_to_ea(get);
        const unsigned size = std::min(put - get, page - (get & (page - 1)));
        if (!ea || ea >= guest.size() || size > guest.size() - ea) return {};
        const auto part = guest.subspan(ea, size);
        result.bytes.insert(result.bytes.end(), part.begin(), part.end());
        get += size;
    }
    if (result.epoch != r1_ce_mapping_epoch() || !valid_slice(result.bytes)) return {};
    return result;
}

// Records must come from the producer, not a second parse of the candidate.
// A first-seen method/value list cannot account for packet IO or repetitions.
bool OfflineFifo::matches_capture(std::uint64_t capture_epoch, std::span<const PacketRecord> packets) const
{
    if (!epoch || epoch != capture_epoch || epoch != r1_ce_mapping_epoch() ||
        bytes.size() != end_io - begin_io || !valid_slice(bytes)) return false;
    auto remaining = std::span(bytes);
    for (const auto& packet : packets) {
        if (remaining.empty() || packet.io != end_io - remaining.size() ||
            packet.header != word(remaining.data())) return false;
        remaining = remaining.subspan(4 * (1 + ((packet.header >> 18) & 0x7ff)));
    }
    return remaining.empty();
}

bool OfflineFifo::replay(unsigned display_id) const
{
    return epoch && epoch == r1_ce_mapping_epoch() && replay_offline_fifo(bytes, display_id);
}

// Only the fixture's 256x256 linear target, fixed MOV shaders and two
// interleaved float4 attributes. The setup is a trusted encoder output,
// never inferred from first-seen register logs or from the candidate bytes.
bool OfflineFifo::validate_triangle(const Snapshot& image, unsigned draw_io,
                                    std::span<const std::uint8_t> trusted_setup,
                                    std::span<const std::uint8_t> trusted_fp) const
{
    if (!epoch || epoch != r1_ce_mapping_epoch() || !image.current() ||
        draw_io < begin_io || draw_io > end_io || draw_io - begin_io != trusted_setup.size() ||
        end_io - draw_io != 24 || bytes.size() != end_io - begin_io ||
        !valid_slice(trusted_setup, true) || !std::equal(trusted_setup.begin(), trusted_setup.end(), bytes.begin()) ||
        image.copy(1, 0x20000, unsigned(bytes.size())) != bytes) return false;

    const auto draw = std::span(bytes).subspan(trusted_setup.size());
    if (!valid_slice(draw) || word(draw.data()) != 0x41808 || word(draw.data() + 4) != 5 ||
        word(draw.data() + 8) != 0x41814 || word(draw.data() + 16) != 0x41808 ||
        word(draw.data() + 20) != 0) return false;
    const unsigned arg = word(draw.data() + 12);
    const unsigned first = arg & 0xffffffu, count = (arg >> 24) + 1;
    if (first != 0 || count != 3 || trusted_fp.size() != 0x10000) return false;
    const auto fp = image.copy(1, 0x10000, 0x10000);
    return std::equal(fp.begin(), fp.end(), trusted_fp.begin(), trusted_fp.end()) &&
           image.copy(1, 0x1000, count * 32).size() == count * 32 &&
           image.copy(0, 0x40000, 256 * 1024).size() == 256 * 1024 && image.current();
}

bool OfflineFifo::consume(OfflineControl& control, unsigned display_id,
                          void (*before_publish)(OfflineControl&))
{
    const auto generation = active_generation();
    const auto owns_slice = [&] {
        const unsigned put = word(control.bytes);
        // A same-address write can revoke the snapshot without changing the map or GET.
        return generation && generation == active_generation() &&
               epoch && epoch == r1_ce_mapping_epoch() && word(control.bytes + 4) == begin_io &&
               !(put & 3u) && put >= end_io;
    };
    if (attempted || bytes.size() != end_io - begin_io || !owns_slice()) return false;
    // Dispatch can have side effects even when presentation or publication fails.
    attempted = true;
    if (!replay(display_id)) return false;
    if (before_publish) before_publish(control);
    if (!owns_slice()) return false;
    const auto be_get = _byteswap_ulong(end_io);
    std::memcpy(control.bytes + 4, &be_get, 4);
    ++control.stores;
    return true;
}

bool replay_offline_fifo(std::span<const std::uint8_t> bytes, unsigned display_id)
{
    if (dispatching || display_id >= 8 || !valid_slice(bytes)) return false;
    dispatching = true;
    failed = false;
    while (!bytes.empty() && !failed) {
        const unsigned h = word(bytes.data()), n = (h >> 18) & 0x7ff, m = h & 0x1ffc;
        const auto* payload = bytes.data() + 4;
        if (n == 1) r1_ce_test_method(nullptr, m, word(payload));
        else if (!rsx_try_quick_run(nullptr, m, payload, n, !(h & 0x40000000))) failed = true;
        bytes = bytes.subspan(4 * (n + 1));
    }
    dispatching = false;
    return !failed && present(display_id) && flush();
}
}
