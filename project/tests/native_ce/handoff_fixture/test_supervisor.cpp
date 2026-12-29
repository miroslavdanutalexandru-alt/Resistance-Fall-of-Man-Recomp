#include "handover.h"
using namespace r1_handover;

#define CHECK(e) do { if (!(e)) return __LINE__; } while (false)

int main(int argc, char** argv) {
    unsigned char vm[8192]{};
    uint64_t regs[32]{};
    regs[3] = 32;
    regs[4] = 128;
    regs[5] = 144;
    regs[6] = 512;
    regs[7] = 1;
    vm[131] = 160;
    vm[147] = 180;
    std::memcpy(vm + 160, "a;b", 4);
    std::memcpy(vm + 180, "LANG=en", 8);
    if (!std::getenv(channel)) {
        Packet p{};
        std::memcpy(vm + 32, "game.self.bak", 14);
        CHECK(!snapshot(p, regs, vm, sizeof vm));
        std::memcpy(vm + 32, "game.self", 10);
        regs[7] = 9999;
        vm[512 + 4095] = 17;
        CHECK(snapshot(p, regs, vm, sizeof vm) && p.data[4095] == 17);
        regs[6] = sizeof vm - 1;
        CHECK(!snapshot(p, regs, vm, sizeof vm));
        return supervise();
    }
    CHECK(receive() && argc == 2);
    CHECK(!std::strcmp(argv[1], menu() ? "game\\EBOOT.elf" : "game\\game.elf"));
    if (!boot.size) {
        CHECK(menu() && !boot.argc);
        std::memcpy(vm + 32, "Game.SELF", 10);
        vm[512] = 42;
        vm[513] = 37;
    } else {
        CHECK(boot.size == 4096 && !boot.data[1]);
        CHECK(boot.argc == 1 && !std::strcmp(boot.args[0], "a;b"));
        CHECK(boot.envc == 1 && !std::strcmp(boot.env[0], "LANG=en"));
        if (menu()) {
            CHECK(boot.data[0] == 43);
            return 0;
        }
        CHECK(boot.data[0] == 42);
        std::memcpy(vm + 32, "EBOOT.BIN", 10);
        vm[512] = 43;
    }
    publish(regs, vm, sizeof vm);
}
