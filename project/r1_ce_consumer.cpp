#include "r1_ce_consumer.h"
#include "r1_ce_mapping.h"
#include <chimera_ce.h>
#include <windows.h>
#include <atomic>
#include <cstring>
#include <string>

namespace r1_ce {
namespace {
struct Block {
    unsigned location, offset;
    std::vector<std::uint8_t> bytes;
};

template<class Blocks>
auto find_bytes(Blocks& blocks, unsigned location, unsigned offset, std::size_t size)
    -> decltype(blocks.front().bytes.data())
{
    if (!size) return nullptr;
    for (auto& block : blocks) {
        if (block.location != location || offset < block.offset) continue;
        const auto delta = offset - block.offset;
        if (delta < block.bytes.size() && size <= block.bytes.size() - delta)
            return block.bytes.data() + delta;
    }
    return nullptr;
}

struct Bridge {
    HMODULE module;
    decltype(&chimera_ce_init) init;
    decltype(&chimera_ce_set_fp_limit) set_fp_limit;
    decltype(&chimera_ce_method) method;
    int (*draws_valid)();
    decltype(&chimera_ce_display) display;
    decltype(&chimera_ce_present) present;
    // Require the window export before calling the status-returning flush.
    // The older DLL exported the same flush name with a void return type.
    decltype(&chimera_ce_flush) flush;
    decltype(&chimera_ce_read_rgba) read_rgba;
    decltype(&chimera_ce_window) window;
    decltype(&chimera_ce_pump) pump;
    decltype(&chimera_ce_shutdown) shutdown;
    Snapshot snapshot;
    std::span<const Block> ranges;
    std::uintptr_t generation;
    unsigned displays;
    bool failed;
};

Bridge bridge{};
// Never reset across DLL unloads: reusing the same guest or host address is not identity.
std::uintptr_t last_generation;
volatile LONG owner;
thread_local bool active;

bool ready()
{
    return active && bridge.generation && !bridge.failed && bridge.snapshot.current();
}

const void* resolve(Borrow span)
{
    if (!span || span.generation != bridge.generation || !span.size) return nullptr;
    return find_bytes(bridge.ranges, span.location, span.offset, span.size);
}

const void* read(void* user, unsigned location, unsigned offset, unsigned bytes)
{
    if (static_cast<DWORD>(InterlockedCompareExchange(&owner, 0, 0)) != GetCurrentThreadId())
        return nullptr;
    const auto generation = reinterpret_cast<std::uintptr_t>(user);
    if (generation != bridge.generation || bridge.failed || !bridge.snapshot.current()) return nullptr;
    if (const auto* data = resolve({generation, location, offset, bytes})) return data;
    bridge.failed = true;
    return nullptr;
}

unsigned fp_limit(void* user, unsigned location, unsigned offset, unsigned cap)
{
    if (!ready() || reinterpret_cast<std::uintptr_t>(user) != bridge.generation) return 0;
    for (const auto& block : bridge.ranges) {
        if (block.location != location || offset < block.offset) continue;
        const auto delta = offset - block.offset;
        if (delta >= block.bytes.size()) continue;
        const auto remaining = block.bytes.size() - delta;
        return remaining < cap ? static_cast<unsigned>(remaining) : cap;
    }
    return 0;
}

bool load()
{
    wchar_t path[32768];
    const DWORD n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n == 32768) return false;
    std::wstring file(path, n);
    const auto separator = file.rfind(L'\\');
    if (separator == std::wstring::npos) return false;
    file.replace(separator + 1, std::wstring::npos, L"chimera_ce.dll");
    bridge.module = LoadLibraryExW(file.c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!bridge.module) return false;
#define R1_BIND(name) \
    bridge.name = reinterpret_cast<decltype(bridge.name)>(GetProcAddress(bridge.module, "chimera_ce_" #name)); \
    if (!bridge.name) return false
    R1_BIND(init);
    bridge.set_fp_limit = reinterpret_cast<decltype(bridge.set_fp_limit)>(
        GetProcAddress(bridge.module, "chimera_ce_set_fp_limit"));
    R1_BIND(method);
    bridge.draws_valid = reinterpret_cast<decltype(bridge.draws_valid)>(
        GetProcAddress(bridge.module, "chimera_ce_draws_valid"));
    R1_BIND(display);
    R1_BIND(present);
    R1_BIND(window);
    R1_BIND(flush);
    R1_BIND(read_rgba);
    R1_BIND(pump);
    R1_BIND(shutdown);
#undef R1_BIND
    return true;
}

void release()
{
    if (bridge.module) FreeLibrary(bridge.module);
    bridge = {};
    InterlockedExchange(&owner, 0);
}
}

struct Snapshot::Image {
    std::uint64_t epoch;
    std::vector<Block> blocks;
    std::shared_ptr<std::atomic<bool>> valid = std::make_shared<std::atomic<bool>>(true);
};

bool Snapshot::current() const
{
    return image && image->valid->load() && image->epoch == r1_ce_mapping_epoch();
}

Snapshot Snapshot::select_draw(std::uint64_t capture_epoch, const DrawInputs& inputs) const
{
    if (!capture_epoch || !current() || image->epoch != capture_epoch) return {};
    if (inputs.method != 0x1814 && inputs.method != 0x1824) return {};
    if (inputs.method == 0x1814 && (inputs.indices.location || inputs.indices.offset || inputs.indices.size))
        return {};
    auto selected = std::make_shared<Image>();
    selected->epoch = capture_epoch;
    // A same-address write can revoke the source without changing the GCM epoch.
    selected->valid = image->valid;
    for (const auto* span : {&inputs.fragment, &inputs.vertices, &inputs.surface, &inputs.indices}) {
        if (span == &inputs.indices && inputs.method == 0x1814) continue;
        const auto* bytes = find_bytes(image->blocks, span->location, span->offset, span->size);
        if (!bytes) return {};
        for (const auto& block : selected->blocks) {
            if (block.location == span->location &&
                block.offset < std::uint64_t(span->offset) + span->size &&
                span->offset < std::uint64_t(block.offset) + block.bytes.size()) return {};
        }
        selected->blocks.push_back({span->location, span->offset, {bytes, bytes + span->size}});
    }
    Snapshot result;
    result.image = std::move(selected);
    return result.current() ? result : Snapshot{};
}

std::vector<std::uint8_t> Snapshot::copy(unsigned location, unsigned offset, unsigned size) const
{
    if (!current()) return {};
    const auto* p = find_bytes(image->blocks, location, offset, size);
    if (!p) return {};
    std::vector<std::uint8_t> result(p, p + size);
    if (!current()) return {};
    return result;
}

bool OfflineMemory::publish(std::span<const Range> ranges)
{
    const auto epoch = r1_ce_mapping_epoch();
    if (!epoch || ranges.empty()) return false;
    std::uint64_t ends[2]{};
    for (const auto& range : ranges) {
        if (range.location > 1 || range.bytes.empty() || range.offset < ends[range.location]) return false;
        const auto limit = range.location == 0 ? 256ull << 20 : 1ull << 32;
        if (range.offset >= limit || range.bytes.size() > limit - range.offset) return false;
        ends[range.location] = std::uint64_t(range.offset) + range.bytes.size();
    }
    auto next = std::make_shared<Snapshot::Image>();
    next->epoch = epoch;
    for (const auto& range : ranges)
        next->blocks.push_back({range.location, range.offset, {range.bytes.begin(), range.bytes.end()}});
    std::lock_guard guard(lock);
    if (epoch != r1_ce_mapping_epoch()) return false;
    if (backing) backing->valid->store(false);
    backing = std::move(next);
    return true;
}

bool OfflineMemory::write(unsigned location, unsigned offset, std::span<const std::uint8_t> bytes)
{
    std::lock_guard guard(lock);
    if (!backing || !backing->valid->load() || backing->epoch != r1_ce_mapping_epoch()) return false;
    auto* p = find_bytes(backing->blocks, location, offset, bytes.size());
    if (!p) return false;
    auto next = std::make_shared<std::atomic<bool>>(true);
    if (!backing->valid->exchange(false)) return false;
    std::memcpy(p, bytes.data(), bytes.size());
    backing->valid = std::move(next);
    return backing->epoch == r1_ce_mapping_epoch();
}

Snapshot OfflineMemory::acquire() const
{
    std::lock_guard guard(lock);
    if (!backing || !backing->valid->load() || backing->epoch != r1_ce_mapping_epoch()) return {};
    Snapshot result;
    // Deep-copy bytes under the writer lock; only the revocation flag is shared.
    result.image = std::make_shared<const Snapshot::Image>(*backing);
    if (!result.current()) return {};
    return result;
}

bool start(unsigned width, unsigned height, const char* title, const Snapshot& snapshot)
{
    if (!width || !height || !title || !snapshot.current()) return false;
    if (InterlockedCompareExchange(&owner, static_cast<LONG>(GetCurrentThreadId()), 0)) return false;
    bridge.snapshot = snapshot;
    bridge.ranges = snapshot.image->blocks;
    if (last_generation == UINTPTR_MAX || !load()) {
        release();
        return false;
    }
    bridge.generation = ++last_generation;
    if (bridge.init(width, height, title, read, reinterpret_cast<void*>(bridge.generation)) != 1) {
        release();
        return false;
    }
    if (bridge.failed || !bridge.snapshot.current()) {
        bridge.shutdown();
        release();
        return false;
    }
    active = true;
    if (bridge.set_fp_limit) bridge.set_fp_limit(fp_limit);
    return true;
}

#ifdef R1_CE_OFFLINE_FIFO
std::uintptr_t active_generation()
{
    return ready() ? bridge.generation : 0;
}
#endif

Borrow borrow(unsigned location, unsigned offset, unsigned size)
{
    if (!ready()) return {};
    const Borrow span{bridge.generation, location, offset, size};
    return resolve(span) ? span : Borrow{};
}

bool invalidate_destination(Borrow destination)
{
    if (!ready() || !resolve(destination) || !flush()) return false;
    // CE has no per-texture eviction API. Retire all aliases together and keep
    // the old storage pinned through shutdown, even after reads are revoked.
    if (!bridge.snapshot.image->valid->exchange(false)) return false;
    bridge.generation = 0;
    bridge.displays = 0;
    return true;
}

bool graphics_method(unsigned method, unsigned arg)
{
    if (!ready()) return false;
    // Only classified NV4097 graphics words. Never pass subchannel/driver
    // commands, reference, report, notify or semaphore writes to CE.
    const bool surface_dma = method == 0x18c || method == 0x194 || method == 0x198;
    if ((method & ~0x1ffcu) || (method < 0x200 && !surface_dma) || method == 0x1800 ||
        method == 0x1d6c || method == 0x1d70 || method == 0x1d74) {
        bridge.failed = true;
        return false;
    }
    bridge.method(method, arg);
    // END checks recording only. Presentation and retirement still require their own checks.
    if (method == 0x1808 && !arg && bridge.draws_valid && bridge.draws_valid() != 1)
        bridge.failed = true;
    return ready();
}

bool display(unsigned id, unsigned offset, unsigned pitch, unsigned width, unsigned height)
{
    if (!ready() || id >= 8) return false;
    bridge.displays &= ~(1u << id);
    if (!pitch || !width || !height ||
        std::uint64_t(pitch) * height > (1ull << 32) - offset) return false;
    bridge.display(id, offset, pitch, width, height);
    bridge.displays |= 1u << id;
    return ready();
}

bool present(unsigned id)
{
    if (!ready() || id >= 8 || !(bridge.displays & (1u << id))) return false;
    if (!bridge.present(id)) bridge.failed = true;
    return ready();
}

bool flush()
{
    if (!ready()) return false;
    if (bridge.flush() != 1) bridge.failed = true;
    return ready();
}

bool StagedArgb::empty() const
{
    return data.empty() || !ready() || !resolve(source);
}

std::vector<std::uint8_t> StagedArgb::take()
{
    std::vector<std::uint8_t> result;
    if (!empty()) result.swap(data);
    return result;
}

StagedArgb stage_local_argb(Borrow surface, unsigned pitch,
                            unsigned x, unsigned y, unsigned width, unsigned height)
{
    if (!ready() || surface.location != 0 || !resolve(surface) ||
        !width || !height || !pitch || (surface.offset & 3) || (pitch & 3) ||
        (std::uint64_t(x) + width) * 4 > pitch ||
        std::uint64_t(y) + height > surface.size / pitch) return {};
    const unsigned stride = width * 4;
    const unsigned size = stride * height;
    StagedArgb staged;
    staged.source = surface;
    auto& bytes = staged.data;
    bytes.resize(size);
    if (bridge.read_rgba(surface.offset, pitch, x, y, width, height, bytes.data(), stride, size) != 1 ||
        !ready() || surface.generation != bridge.generation) return {};
    for (unsigned i = 0; i < size; i += 4) {
        const auto alpha = bytes[i + 3];
        bytes[i + 3] = bytes[i + 2];
        bytes[i + 2] = bytes[i + 1];
        bytes[i + 1] = bytes[i];
        bytes[i] = alpha;
    }
    if (!ready()) return {};
    return staged;
}

void* window()
{
    return ready() ? bridge.window() : nullptr;
}

bool pump()
{
    if (!ready()) return false;
    if (bridge.pump() < 0) bridge.failed = true;
    return ready();
}

bool stop()
{
    if (!active) return false;
    active = false;
    if (bridge.generation && bridge.flush() != 1) bridge.failed = true;
    bridge.generation = 0;
    bridge.shutdown();
    const bool ok = !bridge.failed;
    release();
    return ok;
}
}
