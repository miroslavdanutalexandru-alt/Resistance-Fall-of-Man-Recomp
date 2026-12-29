#include "r1_geometry_pack.h"
#include "hd_ui_game_r1.h"

#include <array>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

namespace {
using Pack = std::unique_ptr<r1_geometry_pack, decltype(&r1_geo_close)>;

bool valid(const char* level)
{
    if (!level || std::strncmp(level, "level", 5)) return false;
    const auto length = std::strlen(level);
    if (length != 7 && length != 8) return false;
    for (size_t i = 5; i < length; ++i)
        if (level[i] < '0' || level[i] > '9') return false;
    return true;
}

r1_geometry_pack* load(const std::string& level)
{
    namespace fs = std::filesystem;
    const auto path = fs::path(L"shadercache\\geometry") / (level + ".r1geo");
    if (!fs::is_regular_file(path)) return nullptr;

    const wchar_t* root = _wgetenv(L"PS3_VFS_ROOT");
    const auto dir = hdgame::find_usrdir(L".", root ? root : L"");
    hdgame::Psarc archive;
    if (dir.empty() || !archive.open(dir / hdgame::archive_name)) return nullptr;

    const std::string prefix = "/packed/levels/" + level + "/ps3level";
    std::vector<uint8_t> main, verts, texs;
    if (!archive.read(prefix + "main.dat", main) ||
        !archive.read(prefix + "verts.dat", verts) ||
        !archive.read(prefix + "texs.dat", texs)) return nullptr;
    return r1_geo_open_guest(path.c_str(), {main.data(), main.size()},
                             {verts.data(), verts.size()}, {texs.data(), texs.size()});
}

struct Loader {
    std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    std::array<char, 9> requested{};
    uint64_t generation = 0;
    bool stopping = false;
    Pack pack{nullptr, r1_geo_close};

    void run()
    {
        std::unique_lock lock(mutex);
        uint64_t seen = 0;
        for (;;) {
            changed.wait(lock, [&] { return stopping || seen != generation; });
            if (stopping) return;
            seen = generation;
            if (!requested[0]) continue;
            const auto level = requested;
            lock.unlock();
            Pack result{nullptr, r1_geo_close};
            try {
                result.reset(load(level.data()));
            } catch (...) {
                // Missing or unreadable optional geometry leaves native draws intact.
            }
            lock.lock();
            if (seen == generation && !stopping) pack = std::move(result);
        }
    }

    void stop()
    {
        if (worker.joinable()) {
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            changed.notify_one();
            worker.join();
        }
        stopping = false;
        requested = {};
        pack.reset();
        generation = 0;
    }

    ~Loader() { stop(); }
} loader;
} // namespace

extern "C" const r1_geometry_pack* r1_geo_level_poll(const char* level)
{
    try {
        std::array<char, 9> next{};
        if (valid(level)) std::memcpy(next.data(), level, std::strlen(level));
        std::lock_guard lock(loader.mutex);
        if (loader.requested != next) {
            loader.pack.reset();
            if (next[0] && !loader.worker.joinable())
                loader.worker = std::thread(&Loader::run, &loader);
            loader.requested = next;
            ++loader.generation;
            loader.changed.notify_one();
        }
        return loader.pack.get();
    } catch (...) {
        return nullptr;
    }
}

extern "C" void r1_geo_level_stop(void)
{
    loader.stop();
}
