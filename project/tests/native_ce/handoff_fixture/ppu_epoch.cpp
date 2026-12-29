#include "ppu_epoch.h"
#include "guest_epoch.h"
#include <atomic>
#include <cstdio>

using Gate = r1_handover::GuestEpoch;
static Gate gate;
static std::atomic<uint64_t> generation{0};

uint64_t r1_ppu_begin() {
    const auto epoch = gate.begin();
    if (epoch) generation.store(epoch);
    return epoch;
}

int r1_ppu_stop(uint64_t epoch) { return gate.request_stop(epoch); }
HANDLE r1_ppu_stop_event() { return gate.stop_event(); }

r1_ppu_ticket r1_ppu_reserve(uint32_t entry) {
    const auto t = gate.reserve(generation.load(), Gate::Kind::ppu, entry);
    return {t.epoch, t.id};
}

void r1_ppu_cancel(r1_ppu_ticket t) { gate.cancel_unstarted({t.epoch, t.id}); }
int r1_ppu_bind(r1_ppu_ticket t) { return gate.bind_current({t.epoch, t.id}); }

int r1_ppu_drain(uint64_t epoch, DWORD timeout) {
    const auto report = gate.drain(epoch, timeout);
    if (report.result == Gate::Result::drained) return 1;
    std::fprintf(stderr, "[PPU] drain blocked epoch=%llu error=%lu live=%u\n",
                 (unsigned long long)epoch, report.error, report.count);
    for (unsigned i = 0; i < report.count; ++i)
        std::fprintf(stderr, "[PPU] host=%lu entry=%08x\n",
                     report.live[i].tid, report.live[i].pc);
    return 0;
}
