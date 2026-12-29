#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace r1_ce {
class Snapshot;
bool replay_offline_fifo(std::span<const std::uint8_t>, unsigned);

struct OfflineControl {
    std::uint8_t bytes[12]{}; // BE PUT, GET, REF
    unsigned stores{};
};

struct PacketRecord {
    unsigned io, header;
};

// The fixture owns stable EA bytes and serializes map changes. An epoch
// revokes an owned slice; it cannot make a concurrent guest read safe.
struct OfflineFifo {
    std::uint64_t epoch{};
    std::vector<std::uint8_t> bytes;
    bool matches_capture(std::uint64_t capture_epoch, std::span<const PacketRecord> packets) const;
    bool replay(unsigned display_id) const;
    bool validate_triangle(const Snapshot&, unsigned draw_io,
                           std::span<const std::uint8_t> trusted_setup,
                           std::span<const std::uint8_t> trusted_fp) const;
    bool consume(OfflineControl&, unsigned display_id,
                 void (*before_publish)(OfflineControl&) = nullptr);
private:
    friend OfflineFifo acquire_offline_fifo(std::span<const std::uint8_t>, unsigned, unsigned);
    unsigned begin_io{}, end_io{};
    bool attempted{};
};
OfflineFifo acquire_offline_fifo(std::span<const std::uint8_t> guest, unsigned get, unsigned put);
}
