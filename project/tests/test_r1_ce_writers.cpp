#include "r1_ce_consumer.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" int exercise_writer(unsigned kind);
extern "C" int exercise_atomic_no_write(unsigned kind);
extern "C" std::uint8_t* vm_base;

int main()
{
    if (_putenv_s("PS3RECOMP_VULKAN_HEADLESS", "1")) return 1;
    static const std::uint8_t pixels[256 * 1024]{};
    const r1_ce::Range ranges[]{{0, 0x40000, pixels}, {1, 0x10000, {vm_base + 0x10000, 256}}};
    constexpr const char* names[]{"PPU", "PUT", "NV3089", "SDCRZ", "SDCRZ zero-to-zero",
                                  "PUTLLC", "PUTLLUC", "PUTQLLUC"};
    r1_ce::OfflineMemory memory;
    for (unsigned kind = 0; kind < std::size(names); ++kind) {
        if (kind == 3 || kind >= 5) std::memset(vm_base + 0xffff, 0xa5, 258);
        if (!memory.publish(ranges)) return 2;
        const auto snapshot = memory.acquire();
        if (!r1_ce::start(256, 256, "R1 writer", snapshot)) return 3;
        struct Cleanup { ~Cleanup() { r1_ce::stop(); } } cleanup;
        const auto surface = r1_ce::borrow(0, 0x40000, sizeof pixels);
        using r1_ce::graphics_method;
        if (!surface || !graphics_method(0x208, 0x108) ||
            !r1_ce::display(0, 0x40000, 1024, 256, 256) ||
            !graphics_method(0x194, 0xfeed0000) || !graphics_method(0x200, 256u << 16) ||
            !graphics_method(0x204, 256u << 16) || !graphics_method(0x20c, 1024) ||
            !graphics_method(0x210, 0x40000) || !graphics_method(0x1d90, 0xff336699) ||
            !graphics_method(0x1d94, 0xf0) || !r1_ce::present(0) || !r1_ce::flush()) return 4;
        if (kind >= 5) {
            auto preserved = r1_ce::stage_local_argb(surface, 1024, 0, 0, 1, 1);
            if (preserved.empty() || !exercise_atomic_no_write(kind) || !snapshot.current() ||
                preserved.take() != std::vector<std::uint8_t>{0xff, 0x33, 0x66, 0x99}) return 20 + kind;
            std::printf("%s dry shadow and failed PUTLLC preserved ff336699\n", names[kind]);
        }
        auto pending = r1_ce::stage_local_argb(surface, 1024, 0, 0, 1, 1);
        if (pending.empty() || !exercise_writer(kind)) return 30 + kind;
        if (snapshot.current() ||
            !pending.take().empty() || r1_ce::borrow(1, 0x10000, 16)) return 5 + kind;
        std::printf("R1 CE writer %s: snapshot and pending ARGB revoked\n", names[kind]);
    }
}
