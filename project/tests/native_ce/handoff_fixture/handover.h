#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace r1_handover {
constexpr DWORD transferred = 0x52314345;
constexpr int failure = 91;
constexpr char channel[] = "R1_CE_HANDOVER";
struct Packet {
    char path[1024];
    char args[30][512], env[30][512];
    uint32_t argc, envc, size;
    unsigned char data[4096];
};
inline Packet boot{};
inline Packet* outgoing;

inline bool direct_level(bool profile) {
    const auto hidden = std::getenv("RSX_START_BACKGROUND");
    if ((profile && (!hidden || std::strcmp(hidden, "1"))) || std::getenv(channel) || std::getenv("R1_CE_IMAGE"))
        return false;
    FILE* file = std::fopen("logs\\exitspawn_data.bin", "rb");
    if (!file) return false;
    const bool complete = std::fread(boot.data, 1, sizeof boot.data, file) == sizeof boot.data &&
                          std::fgetc(file) == EOF && !std::ferror(file);
    std::fclose(file);
    if (!complete) return false;
    strcpy_s(boot.path, "/dev_bdvd/PS3_GAME/USRDIR/game.self");
    if (profile) {
        strcpy_s(boot.args[0], "-nomovies");
        strcpy_s(boot.args[1], "-checkpoint");
        strcpy_s(boot.args[2], "2");
        boot.argc = 3;
    }
    boot.size = sizeof boot.data;
    std::memset(boot.data + 0x10, 0, 4);
    boot.data[0x14] = profile ? 40 : 20;
    return true;
}

inline bool menu() {
    static const bool frontend = [] {
        const char* image = std::getenv("R1_CE_IMAGE");
        return image && !std::strcmp(image, "menu");
    }();
    return frontend;
}

inline bool valid(const Packet& p, bool& frontend) {
    if (!std::memchr(p.path, 0, sizeof p.path) || p.argc > 30 || p.envc > 30 ||
        (p.size && p.size != sizeof p.data)) return false;
    const char* base = p.path;
    for (auto s = p.path; *s; ++s)
        if (*s == '/' || *s == '\\') base = s + 1;
    frontend = !_stricmp(base, "EBOOT.BIN");
    if (!frontend && _stricmp(base, "game.self")) return false;
    for (unsigned i = 0; i < p.argc; ++i)
        if (!std::memchr(p.args[i], 0, sizeof p.args[i])) return false;
    for (unsigned i = 0; i < p.envc; ++i)
        if (!std::memchr(p.env[i], 0, sizeof p.env[i])) return false;
    return true;
}

// A private inherited section lives only as long as this play session. Each
// child snapshots its input before it can publish the next boot request.
inline int supervise() {
    SECURITY_ATTRIBUTES attrs{sizeof attrs, nullptr, TRUE};
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, &attrs, PAGE_READWRITE,
                                        0, sizeof(Packet), nullptr);
    if (!section) return failure;
    auto p = static_cast<Packet*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(Packet)));
    wchar_t exe[32768];
    DWORD n = GetModuleFileNameW(nullptr, exe, 32768);
    int result = failure;
    if (p && n && n < 32768 && SetEnvironmentVariableA(channel,
            std::to_string(reinterpret_cast<uintptr_t>(section)).c_str())) {
        if (boot.path[0]) *p = boot;
        else strcpy_s(p->path, "/dev_bdvd/PS3_GAME/USRDIR/EBOOT.BIN");
        bool frontend;
        while (valid(*p, frontend)) {
            if (!SetEnvironmentVariableA("R1_CE_IMAGE", frontend ? "menu" : "level") ||
                !SetEnvironmentVariableA("PS3_BOOT_PATH", p->path)) break;
            std::wstring cmd = L"\"" + std::wstring(exe) +
                (frontend ? L"\" game\\EBOOT.elf" : L"\" game\\game.elf");
            STARTUPINFOW si{sizeof si};
            si.dwFlags = STARTF_USESHOWWINDOW;
            const char* background = std::getenv("RSX_START_BACKGROUND");
            si.wShowWindow = background && !std::strcmp(background, "1") ? SW_HIDE : SW_SHOWNOACTIVATE;
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                nullptr, &si, &pi)) break;
            CloseHandle(pi.hThread);
            DWORD status;
            bool ok = WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                      GetExitCodeProcess(pi.hProcess, &status);
            CloseHandle(pi.hProcess);
            if (!ok) break;
            if (status != transferred) {
                result = static_cast<int>(status);
                break;
            }
        }
    }
    if (p) UnmapViewOfFile(p);
    CloseHandle(section);
    return result;
}

inline bool receive() {
    auto value = std::getenv(channel);
    if (!value || !*value) return false;
    char* end;
    auto section = reinterpret_cast<HANDLE>(std::strtoull(value, &end, 10));
    if (*end || !section) return false;
    outgoing = static_cast<Packet*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(Packet)));
    if (!outgoing) return false;
    CloseHandle(section);
    boot = *outgoing;
    *outgoing = {};
    bool frontend;
    return valid(boot, frontend) && frontend == menu();
}

inline bool snapshot(Packet& p, const uint64_t* gpr, const unsigned char* vm, uint64_t limit) {
    auto read = [&](uint64_t ea, void* out, size_t count) {
        return vm && ea && ea < limit && count <= limit - ea &&
               ReadProcessMemory(GetCurrentProcess(), vm + ea, out, count, nullptr);
    };
    auto text = [&](uint64_t ea, auto& dest) {
        for (size_t i = 0; i < sizeof dest; ++i) {
            if (!read(ea + i, &dest[i], 1)) return false;
            if (!dest[i]) return true;
        }
        return false;
    };
    auto vector = [&](uint64_t ea, auto& dest, uint32_t& count) {
        if (!ea) return true;
        for (; count < 30; ++count) {
            uint32_t ptr;
            if (!read(ea + 4 * count, &ptr, 4)) return false;
            if (!ptr) break;
            if (!text(_byteswap_ulong(ptr), dest[count])) return false;
        }
        return true;
    };
    p = {};
    bool frontend;
    if (!text(uint32_t(gpr[3]), p.path) || !valid(p, frontend) ||
        !vector(uint32_t(gpr[4]), p.args, p.argc) ||
        !vector(uint32_t(gpr[5]), p.env, p.envc)) return false;
    auto size = uint32_t(gpr[7]);
    if (uint32_t(gpr[6]) && size) {
        p.size = sizeof p.data;
        if (!read(uint32_t(gpr[6]), p.data, size < p.size ? size : p.size)) return false;
    }
    return true;
}

[[noreturn]] inline void publish(const uint64_t* gpr, const unsigned char* vm,
                                uint64_t limit = 1ull << 32) {
    static LONG claimed;
    if (InterlockedExchange(&claimed, 1)) {
        for (;;) Sleep(INFINITE);
    }
    if (!outgoing || !snapshot(*outgoing, gpr, vm, limit)) ExitProcess(failure);
    std::fflush(stderr);
    ExitProcess(transferred);
}
}
