#pragma once
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static bool r1_ce_play_ready()
{
    char cwd[MAX_PATH], expected[MAX_PATH], stage[MAX_PATH];
    const char* sound = getenv("R1_CE_INTERACTIVE_AUDIO");
    if (!sound || strcmp(sound, "1") || getenv("RSX_START_BACKGROUND")) {
        if (_putenv_s("PS3_MUTE", "1") || _putenv_s("PORT_VOLUME", "0")) return false;
    }
    const DWORD n = GetCurrentDirectoryA(MAX_PATH, cwd);
    const DWORD len = GetFullPathNameA(R1_PLAY_STAGE, MAX_PATH, stage, nullptr);
    if (!n || n >= MAX_PATH || !len || len >= MAX_PATH || _stricmp(cwd, stage)) return false;
    const char* root = getenv("PS3_GAMEDATA_ROOT");
    const char* saves = getenv("RFOM_SAVE_DIR");
    const DWORD size = GetFullPathNameA("saves", MAX_PATH, expected, nullptr);
    if (!root || !saves || !size || size >= MAX_PATH ||
        _stricmp(root, expected) || _stricmp(saves, expected)) return false;
    for (const char* dir : {cwd, expected}) {
        const DWORD attrs = GetFileAttributesA(dir);
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    }
#ifdef R1_CE_YORK_BENCH
    for (const char* key : {"RFOM_BENCH", "RSX_START_BACKGROUND", "PS3_MUTE"})
        if (!getenv(key) || strcmp(getenv(key), "1")) return false;
#else
    if (getenv("RFOM_BENCH")) return false;
#endif
    for (const char* key : {"RFOM_BENCH_SCRIPT", "RFOM_BENCH_QUIT",
                            "PAD_SCRIPT", "PAD_STICK", "PAD_AUTOPRESS", "PAD_FILE",
                            "PAD_SWEEP", "PAD_AIM_TEST", "YDKJ_INJECT_PAD", "FREEZE_RELAUNCH",
                            "PS3RECOMP_FRAME_GRAB", "R1_CE_DESKTOP"})
        if (getenv(key)) return false;
    return true;
}
