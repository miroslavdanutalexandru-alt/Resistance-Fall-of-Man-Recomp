#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

static uint32_t script, global_lock;
static const char* level = "loading";
static void rfx_level_name(char* buf, int cap) { snprintf(buf, cap, "%s", level); }
static uint32_t vm_read32(uint32_t ea)
{
    if (ea == 0x006BD648u - 0x77E4u) return 0x17f5c;
    if (ea == 0x10000) return 0x20000;
    if (ea == 0x20000) return global_lock;
    if (ea == 0x33f04) return script;
    return 1;
}
#include "control_images.inc"

int main()
{
    if (!CreateDirectoryA("logs", nullptr)) return 1;
    ULONGLONG now = 1000;
    auto tick = [&]() {
        now += 50;
        r1_control_image(0x30000, now, now);
        return GetFileAttributesA("logs\\control.req") != INVALID_FILE_ATTRIBUTES;
    };
    for (unsigned phase = 0; phase < 4; ++phase) {
        level = phase ? "level40" : "loading";
        script = phase == 1 ? 1 : phase == 2 ? 2 : 0;
        global_lock = phase == 3;
        for (int i = 0; i < 20; ++i) if (tick()) return 2;
    }
    global_lock = 0;
    for (int shot = 1; shot <= 3; ++shot) {
        for (int i = 0; i < 10; ++i) if (tick()) return 3;
        if (!tick()) return 4;
        FILE* f = fopen("logs\\control.ppm", "wb");
        if (!f) return 5;
        fputs("P6\n2 1\n255\nABCDEF", f);
        fclose(f);
        if (!DeleteFileA("logs\\control.req") || tick()) return 6;
        char path[64];
        snprintf(path, sizeof path, "logs\\control-%d.ppm", shot);
        if (!DeleteFileA(path)) return 7;
    }
    for (int i = 0; i < 20; ++i) if (tick()) return 8;
    return RemoveDirectoryA("logs") ? 0 : 9;
}
