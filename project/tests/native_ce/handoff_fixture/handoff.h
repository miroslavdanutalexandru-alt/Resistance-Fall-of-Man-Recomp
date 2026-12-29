#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace handoff {
enum class Image { frontend, game };

inline std::optional<Image> select_image(std::string path) {
    if (path.find('\0') != std::string::npos) return {};
    path.erase(0, path.find_last_of("/\\") + 1);
    for (char& c : path)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (path == "eboot.bin") return Image::frontend;
    if (path == "game.self") return Image::game;
    return {};
}

using Block = std::array<std::uint8_t, 0x1000>;
struct Boot {
    std::string path;
    std::vector<std::string> argv, envp;
    std::optional<Block> data;
    std::int32_t priority = 0;
    std::uint64_t flags = 0;
};

struct Guest {
    const Image image;
    const Boot& boot;
    std::array<std::uint8_t, 0x4000> ram{};
    std::array<std::uint64_t, 32> gpr{};

    Guest(Image selected, const Boot& args) : image(selected), boot(args) {
        if (args.data)
            std::copy(args.data->begin(), args.data->end(), ram.end() - args.data->size());
    }
};

// One mailbox per guest. The entry point must join its producers before returning.
class Exitspawn {
    const Guest& g;
    std::mutex lock;
    std::optional<Boot> next;
    bool closed = false;

    static bool text(const Guest& g, std::uint32_t ea, std::string& out) {
        if (!ea || ea >= g.ram.size()) return false;
        auto start = g.ram.begin() + ea;
        auto end = std::find(start, g.ram.end(), 0);
        if (end == g.ram.end()) return false;
        out.assign(start, end);
        return true;
    }

    static bool strings(const Guest& g, std::uint32_t ea, std::vector<std::string>& out) {
        if (!ea) return true;
        for (int i = 0; i < 30; ++i, ea += 4) {
            if (ea > g.ram.size() - 4) return false;
            std::uint32_t ptr = 0;
            for (int j = 0; j < 4; ++j) ptr = (ptr << 8) | g.ram[ea + j];
            if (!ptr) break;
            if (!text(g, ptr, out.emplace_back())) return false;
        }
        return true;
    }

public:
    explicit Exitspawn(const Guest& guest) : g(guest) {}

    bool request() {
        std::lock_guard<std::mutex> guard(lock);
        if (closed || next) return false;
        const auto ea = [&](int n) { return static_cast<std::uint32_t>(g.gpr[n]); };
        Boot b;
        if (!text(g, ea(3), b.path) || !select_image(b.path) ||
            !strings(g, ea(4), b.argv) || !strings(g, ea(5), b.envp)) return false;
        if (ea(6) && ea(7)) {
            const auto count = std::min<std::size_t>(ea(7), Block{}.size());
            if (ea(6) > g.ram.size() - count) return false;
            std::copy_n(g.ram.begin() + ea(6), count, b.data.emplace().begin());
        }
        b.priority = static_cast<std::int32_t>(ea(8));
        b.flags = g.gpr[9];
        next = std::move(b);
        return true;
    }

    std::optional<Boot> close() {
        std::lock_guard<std::mutex> guard(lock);
        if (closed) return {};
        closed = true;
        return std::move(next);
    }
};

enum class Result { exited, unknown_image, boot_limit, failed };
using Entry = bool (*)(Guest&, Exitspawn&);

inline Result run(Boot boot, Entry frontend, Entry game, unsigned budget) {
    while (budget--) {
        const auto image = select_image(boot.path);
        if (!image) return Result::unknown_image;
        std::optional<Boot> transfer;
        {
            Guest guest(*image, boot);
            Exitspawn mailbox(guest);
            const auto entry = *image == Image::frontend ? frontend : game;
            if (!entry || !entry(guest, mailbox)) return Result::failed;
            transfer = mailbox.close();
        } // Drop all guest state before replacing boot and dispatching the next image.
        if (!transfer) return Result::exited;
        boot = std::move(*transfer);
    }
    return Result::boot_limit;
}
} // namespace handoff
