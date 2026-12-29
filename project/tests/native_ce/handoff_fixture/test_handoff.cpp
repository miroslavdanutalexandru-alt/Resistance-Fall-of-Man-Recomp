#include "handoff.h"
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace handoff;

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::abort(); \
} } while (false)

static constexpr char level[] = "/dev_bdvd/PS3_GAME/USRDIR/game.self";
static constexpr char menu[] = "EBOOT.BIN";

template<std::size_t N>
static void put(Guest& g, unsigned ea, const char (&s)[N]) {
    std::copy_n(s, N, g.ram.begin() + ea);
}

static std::string sequence;
static bool frontend(Guest& g, Exitspawn& spawn) {
    CHECK(g.image == Image::frontend);
    CHECK(g.boot.argv.empty() && g.boot.envp.empty() && !g.boot.data);
    CHECK(g.gpr[9] == 0 && g.ram[0x3000] == 0);
    sequence += 'F';
    if (sequence == "FGF") return true;
    put(g, 32, level);
    put(g, 0x120, "a;b");
    put(g, 0x140, "LANG=en");
    g.ram[102] = 1; g.ram[103] = 0x20; // big-endian argv[0]
    g.ram[202] = 1; g.ram[203] = 0x40;
    g.ram[300] = 42;
    g.ram[301] = 99;
    g.gpr[3] = 32; g.gpr[4] = 100; g.gpr[5] = 200;
    g.gpr[6] = 300; g.gpr[7] = 1;
    g.gpr[8] = 1001; g.gpr[9] = 1ull << 40;
    CHECK(spawn.request());
    g.ram.fill(0xff);
    return true;
}

static bool game(Guest& g, Exitspawn& spawn) {
    CHECK(g.image == Image::game && g.boot.path == level);
    CHECK(g.boot.argv == std::vector<std::string>{"a;b"});
    CHECK(g.boot.envp == std::vector<std::string>{"LANG=en"});
    CHECK(g.boot.priority == 1001 && g.boot.flags == 1ull << 40);
    CHECK(g.gpr[3] == 0 && g.ram[300] == 0);
    CHECK(g.ram[0x3000] == 42);
    CHECK(std::all_of(g.ram.begin() + 0x3001, g.ram.end(), [](auto b) { return !b; }));
    sequence += 'G';
    put(g, 32, menu);
    g.gpr[3] = 32;
    return spawn.request();
}

static void bounds_and_lifetime(const Boot& boot) {
    Guest g(Image::frontend, boot);
    Exitspawn spawn(g);
    g.gpr[3] = 32;
    put(g, 32, "game.self.bak");
    CHECK(!spawn.request());
    put(g, 32, level);
    g.gpr[4] = 0xfffffffe;
    CHECK(!spawn.request());
    g.gpr[4] = 0;
    g.gpr[6] = 0x3001; g.gpr[7] = 0xffffffff;
    CHECK(!spawn.request());
    g.gpr[6] = 0x3000;
    g.ram.back() = 7;
    bool a = false, b = false;
    std::thread first([&] { a = spawn.request(); });
    std::thread second([&] { b = spawn.request(); });
    first.join();
    second.join();
    CHECK(a != b);
    auto next = spawn.close();
    CHECK(next && next->data && next->data->back() == 7);
    CHECK(!spawn.request() && !spawn.close());
}

int main() {
    Boot boot;
    boot.path = "unknown";
    CHECK(run(boot, frontend, game, 1) == Result::unknown_image);
    boot.path = "Game.SELF";
    CHECK(run(boot, nullptr, [](Guest&, Exitspawn&) { return true; }, 1) == Result::exited);
    boot.path = menu;
    CHECK(run(boot, frontend, game, 3) == Result::exited && sequence == "FGF");
    sequence.clear();
    CHECK(run(boot, frontend, game, 1) == Result::boot_limit && sequence == "F");
    sequence.clear();
    CHECK(run(boot, [](Guest& g, Exitspawn& spawn) {
        CHECK(frontend(g, spawn));
        return false;
    }, game, 2) == Result::failed && sequence == "F");
    bounds_and_lifetime(boot);
    std::puts("handoff fixture passed");
}
