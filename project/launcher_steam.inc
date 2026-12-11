// launcher_steam.inc - "Add to Steam": adds Launcher.exe to Steam as a non-Steam game, with the game's
// own PS3 key art (PS3_GAME\PIC1.PNG, ICON0.PNG) as the library artwork. Shared by the R1 / R2 / R3
// launchers (needs g_dir, path_of, gf_path and g_hw from launcher.cpp).
//
// shortcuts.vdf is Steam's binary KeyValues file: type byte (0 = map, 1 = string, 2 = int32,
// 7 = uint64, 8 = end of map), NUL-terminated key, value. The file is parsed in full first; if it
// doesn't parse, nothing is written. A copy is kept as shortcuts.vdf.bak_port before every change.
// Steam keeps the list in memory and writes it back on exit, so Steam has to be closed.

#include <shlwapi.h>
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shlwapi.lib")

namespace steamsc {

static uint32_t crc32(const std::string& s)
{
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : s) {
        c ^= b;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static std::string reg_str(HKEY root, const char* key, const char* name)
{
    char buf[MAX_PATH * 2] = {}; DWORD n = sizeof buf;
    if (RegGetValueA(root, key, name, RRF_RT_REG_SZ, NULL, buf, &n) != ERROR_SUCCESS) return "";
    return buf;
}

static bool steam_running()
{
    DWORD pid = 0, n = sizeof pid;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", "pid", RRF_RT_REG_DWORD, NULL, &pid, &n) != ERROR_SUCCESS || !pid)
        return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0; const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    char exe[MAX_PATH] = {}; DWORD el = MAX_PATH;
    const bool named = QueryFullProcessImageNameA(h, 0, exe, &el) && StrStrIA(exe, "steam.exe") != NULL;
    CloseHandle(h);
    return alive && named;
}

struct Parsed { size_t shortcuts_end = 0; int next_index = 0; uint32_t existing_appid = 0; bool found = false; };

static std::string lower_unquoted(std::string s)
{
    s.erase(std::remove(s.begin(), s.end(), '"'), s.end());
    for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
    std::replace(s.begin(), s.end(), '/', '\\');
    return s;
}

// Walks one map starting after its key. depth 1 = the "shortcuts" map, depth 2 = one shortcut.
static bool walk(const std::string& d, size_t& p, int depth, Parsed& out, const std::string& want_exe,
                 std::string* exe_out, uint32_t* appid_out)
{
    while (p < d.size()) {
        const unsigned char t = (unsigned char)d[p++];
        if (t == 0x08) return true;
        const size_t ke = d.find('\0', p); if (ke == std::string::npos) return false;
        const std::string key = d.substr(p, ke - p); p = ke + 1;
        if (t == 0x00) {
            if (depth == 1) {
                char* end = nullptr; const long idx = strtol(key.c_str(), &end, 10);
                if (end && *end == 0 && idx + 1 > out.next_index) out.next_index = (int)idx + 1;
                std::string exe; uint32_t appid = 0;
                if (!walk(d, p, 2, out, want_exe, &exe, &appid)) return false;
                if (!exe.empty() && lower_unquoted(exe) == want_exe) { out.found = true; out.existing_appid = appid; }
            } else if (!walk(d, p, depth + 1, out, want_exe, nullptr, nullptr)) return false;
        } else if (t == 0x01) {
            const size_t ve = d.find('\0', p); if (ve == std::string::npos) return false;
            if (exe_out && depth == 2 && _stricmp(key.c_str(), "exe") == 0) *exe_out = d.substr(p, ve - p);
            p = ve + 1;
        } else if (t == 0x02) {
            if (p + 4 > d.size()) return false;
            if (appid_out && depth == 2 && _stricmp(key.c_str(), "appid") == 0) memcpy(appid_out, d.data() + p, 4);
            p += 4;
        } else if (t == 0x07) {
            if (p + 8 > d.size()) return false;
            p += 8;
        } else return false;
    }
    return false;
}

static bool parse(const std::string& d, const std::string& want_exe, Parsed& out)
{
    static const char hdr[] = "\0shortcuts";   // type 0 + key
    if (d.size() < sizeof hdr + 2 || memcmp(d.data(), hdr, sizeof hdr - 1) != 0 || d[sizeof hdr - 1] != '\0') return false;
    size_t p = sizeof hdr;
    if (!walk(d, p, 1, out, want_exe, nullptr, nullptr)) return false;
    out.shortcuts_end = p - 1;                 // the 0x08 that closes "shortcuts"
    return p < d.size() && (unsigned char)d[p] == 0x08;
}

static void put_str(std::string& o, const char* k, const std::string& v) { o += '\x01'; o += k; o += '\0'; o += v; o += '\0'; }
static void put_int(std::string& o, const char* k, uint32_t v) { o += '\x02'; o += k; o += '\0'; o.append((const char*)&v, 4); }

static std::string entry(int index, uint32_t appid, const std::string& name, const std::string& exe, const std::string& dir)
{
    std::string o; o += '\0'; o += std::to_string(index); o += '\0';
    put_int(o, "appid", appid);
    put_str(o, "AppName", name);
    put_str(o, "Exe", "\"" + exe + "\"");
    put_str(o, "StartDir", "\"" + dir + "\\\"");
    put_str(o, "icon", exe);
    put_str(o, "ShortcutPath", "");
    put_str(o, "LaunchOptions", "");
    put_int(o, "IsHidden", 0); put_int(o, "AllowDesktopConfig", 1); put_int(o, "AllowOverlay", 1);
    put_int(o, "OpenVR", 0); put_int(o, "Devkit", 0); put_str(o, "DevkitGameID", ""); put_int(o, "DevkitOverrideAppID", 0);
    put_int(o, "LastPlayTime", 0); put_str(o, "FlatpakAppID", "");
    o += '\0'; o += "tags"; o += '\0'; o += '\x08';
    o += '\x08';
    return o;
}

static bool read_file(const std::string& p, std::string& d)
{
    FILE* f = fopen(p.c_str(), "rb"); if (!f) return false;
    char buf[65536]; size_t n; d.clear();
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) d.append(buf, n);
    fclose(f); return true;
}

static bool write_atomic(const std::string& p, const std::string& d)
{
    const std::string tmp = p + ".tmp_port";
    FILE* f = fopen(tmp.c_str(), "wb"); if (!f) return false;
    const bool ok = fwrite(d.data(), 1, d.size(), f) == d.size();
    if (fclose(f) != 0 || !ok) { DeleteFileA(tmp.c_str()); return false; }
    if (!MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileA(tmp.c_str()); return false; }
    return true;
}

// Copies art into grid\ without replacing pictures the player already set.
static void copy_art(const std::string& grid, uint32_t appid)
{
    SHCreateDirectoryExA(NULL, grid.c_str(), NULL);
    const std::string id = std::to_string(appid);
    const std::string pic1 = gf_path("PS3_GAME\\PIC1.PNG"), icon0 = gf_path("PS3_GAME\\ICON0.PNG");
    const struct { std::string src, dst; } art[] = {
        { pic1, grid + "\\" + id + "_hero.png" },   // library background
        { icon0, grid + "\\" + id + ".png" },       // wide capsule
    };
    for (auto& a : art)
        if (GetFileAttributesA(a.src.c_str()) != INVALID_FILE_ATTRIBUTES) CopyFileA(a.src.c_str(), a.dst.c_str(), TRUE);
}

static std::string add_at(const std::string& steam, const char* game_name);

// Returns a message for the player.
static std::string add(const char* game_name)
{
    std::string steam = reg_str(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath");
    std::replace(steam.begin(), steam.end(), '/', '\\');
    if (steam.empty() || GetFileAttributesA((steam + "\\userdata").c_str()) == INVALID_FILE_ATTRIBUTES)
        return "Steam was not found on this PC (or you haven't signed in to it yet).";
    if (steam_running())
        return "Please close Steam first (Steam menu > Exit), then press Add to Steam again. "
               "Steam rewrites its list of non-Steam games when it closes.";
    return add_at(steam, game_name);
}

static std::string add_at(const std::string& steam, const char* game_name)
{
    const std::string exe = path_of("Launcher.exe");
    const std::string want = lower_unquoted(exe);
    const uint32_t appid = crc32("\"" + exe + "\"" + game_name) | 0x80000000u;

    int added = 0, already = 0, failed = 0;
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA((steam + "\\userdata\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "Steam has no signed-in users yet.";
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !isdigit((unsigned char)fd.cFileName[0]) || !strcmp(fd.cFileName, "0")) continue;
        const std::string cfg = steam + "\\userdata\\" + fd.cFileName + "\\config";
        if (GetFileAttributesA((cfg + "\\localconfig.vdf").c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        const std::string vdf = cfg + "\\shortcuts.vdf";
        std::string d; Parsed ps;
        if (!read_file(vdf, d) || d.empty()) {
            d = std::string("\0shortcuts\0", 11) + "\x08\x08";
        }
        if (!parse(d, want, ps)) { failed++; continue; }
        if (ps.found) { copy_art(cfg + "\\grid", ps.existing_appid ? ps.existing_appid : appid); already++; continue; }
        const std::string out = d.substr(0, ps.shortcuts_end) + entry(ps.next_index, appid, game_name, exe, std::string(g_dir)) + d.substr(ps.shortcuts_end);
        Parsed check;
        if (!parse(out, want, check) || !check.found) { failed++; continue; }
        if (GetFileAttributesA(vdf.c_str()) != INVALID_FILE_ATTRIBUTES) CopyFileA(vdf.c_str(), (vdf + ".bak_port").c_str(), FALSE);
        if (!write_atomic(vdf, out)) { failed++; continue; }
        copy_art(cfg + "\\grid", appid);
        added++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    if (added) return std::string(game_name) + " was added to your Steam library (start Steam to see it). It opens this launcher.";
    if (already) return std::string(game_name) + " is already in your Steam library.";
    if (failed) return "Steam's list of non-Steam games couldn't be read, so nothing was changed.";
    return "No Steam user was found on this PC. Sign in to Steam once, close it, and try again.";
}

} // namespace steamsc
