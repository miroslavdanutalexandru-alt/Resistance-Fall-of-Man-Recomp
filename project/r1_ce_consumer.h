#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace r1_ce {

// Stable offline input, copied on publication. Never pass mutable guest pointers.
struct Range {
    unsigned location;
    unsigned offset;
    std::span<const std::uint8_t> bytes;
};

struct Borrow;
struct DrawSpan {
    unsigned location, offset, size;
};
struct DrawInputs {
    unsigned method;
    DrawSpan fragment, vertices, surface;
    DrawSpan indices{};
};
class Snapshot {
public:
    bool current() const;
    Snapshot select_draw(std::uint64_t capture_epoch, const DrawInputs& inputs) const;
    std::vector<std::uint8_t> copy(unsigned location, unsigned offset, unsigned size) const;
private:
    friend class OfflineMemory;
    friend bool start(unsigned, unsigned, const char*, const Snapshot&);
    friend bool invalidate_destination(Borrow);
    struct Image;
    std::shared_ptr<const Image> image;
};

class OfflineMemory {
public:
    bool publish(std::span<const Range> ranges);
    bool write(unsigned location, unsigned offset, std::span<const std::uint8_t> bytes);
    Snapshot acquire() const;
private:
    mutable std::mutex lock;
    std::shared_ptr<Snapshot::Image> backing;
};

struct Borrow {
    std::uintptr_t generation;
    unsigned location, offset, size;
    explicit operator bool() const { return generation != 0; }
};

// For a single FIFO owner before any other backend starts. Not a live GCM hook.
bool start(unsigned width, unsigned height, const char* title, const Snapshot& snapshot);
#ifdef R1_CE_OFFLINE_FIFO
std::uintptr_t active_generation();
#endif
Borrow borrow(unsigned location, unsigned offset, unsigned size);
// External changes require a fresh publication after retirement.
bool invalidate_destination(Borrow destination);
bool graphics_method(unsigned method, unsigned arg);
bool display(unsigned id, unsigned offset, unsigned pitch, unsigned width, unsigned height);
bool present(unsigned id);
bool flush();
class StagedArgb {
public:
    bool empty() const;
    std::vector<std::uint8_t> take();
private:
    friend StagedArgb stage_local_argb(Borrow, unsigned, unsigned, unsigned, unsigned, unsigned);
    Borrow source{};
    std::vector<std::uint8_t> data;
};

// Exact-base local 1x linear A8R8G8B8 only. Empty on failure, no guest writes.
StagedArgb stage_local_argb(Borrow surface, unsigned pitch,
                            unsigned x, unsigned y, unsigned width, unsigned height);
void* window();
bool pump();
bool stop();

}
