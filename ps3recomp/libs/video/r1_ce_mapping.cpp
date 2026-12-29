#include "r1_ce_mapping.h"
#include <atomic>

// Only revokes immutable CE snapshots. It does not lock the guest page tables.
static std::atomic<uint64_t> epoch{1};
static std::atomic<unsigned> writers{0};

void r1_ce_mapping_begin(void)
{
    ++writers;
}

void r1_ce_mapping_end(void)
{
    auto value = epoch.load();
    while (value && !epoch.compare_exchange_weak(value, value + 1)) {}
    --writers;
}

uint64_t r1_ce_mapping_epoch(void)
{
    const auto before = epoch.load();
    return writers.load() == 0 && before == epoch.load() ? before : 0;
}
