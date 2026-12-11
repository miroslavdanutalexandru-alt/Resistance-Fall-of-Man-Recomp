// launcher_share.inc - settings share code: "Copy settings code" puts every launcher option that differs from
// its default on the clipboard as one line of text (R1-SET1:<base64>), "Paste settings code" applies one.
// Shared by the R1 / R2 / R3 launchers (needs g_set, save_settings, g_hw, toast from launcher.cpp;
// SHARE_GAME_TAG must be defined; SHARE_HAS_FOV adds R1's g_fov).
// PC-specific choices (monitor, save location, game files folder) are never shared. Unknown keys and values
// from another version are skipped, so an old or newer code only applies what this launcher knows.

namespace sharecode {

// PC-specific or personal choices are never shared: monitor, save location, game files folder, update check,
// language, benchmark clock.
static const char* const k_skip[] = { "monitor", "savedir", "gamefiles", "updates", "language", "benchclock", nullptr };

static bool skipped(const char* key)
{
    for (int i = 0; k_skip[i]; i++) if (!_stricmp(key, k_skip[i])) return true;
    return false;
}

static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static std::string b64(const std::string& in)
{
    std::string o; int val = 0, bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c; bits += 8;
        while (bits >= 0) { o += k_b64[(val >> bits) & 0x3F]; bits -= 6; }
    }
    if (bits > -6) o += k_b64[((val << 8) >> (bits + 8)) & 0x3F];
    return o;
}

static bool unb64(const std::string& in, std::string& out)
{
    out.clear(); int val = 0, bits = -8;
    for (char c : in) {
        const char* p = strchr(k_b64, c);
        if (!p || !c) return false;
        val = (val << 6) + (int)(p - k_b64); bits += 6;
        if (bits >= 0) { out += (char)((val >> bits) & 0xFF); bits -= 8; }
    }
    return true;
}

static std::string prefix() { return std::string(SHARE_GAME_TAG) + "-SET1:"; }

static std::string make_code(int* count)
{
    std::string text; int n = 0;
    for (auto& s : g_set) {
        if (s.hidden || s.sel == s.def || skipped(s.key)) continue;
        text += s.key; text += '='; text += s.choices[s.sel].value; text += '\n'; n++;
    }
#ifdef SHARE_HAS_FOV
    if (g_fov != FOV_DEF) { text += "fov=" + std::to_string(g_fov) + "\n"; n++; }
#endif
    if (count) *count = n;
    return prefix() + b64(text);
}

static bool clip_set(const std::string& s)
{
    if (!OpenClipboard(g_hw)) return false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1);
    bool ok = false;
    if (h) {
        memcpy(GlobalLock(h), s.c_str(), s.size() + 1); GlobalUnlock(h);
        ok = SetClipboardData(CF_TEXT, h) != NULL;
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    return ok;
}

static std::string clip_get()
{
    std::string s;
    if (!OpenClipboard(g_hw)) return s;
    if (HANDLE h = GetClipboardData(CF_TEXT)) {
        if (const char* p = (const char*)GlobalLock(h)) { s.assign(p, strnlen(p, 1 << 20)); GlobalUnlock(h); }
    }
    CloseClipboard();
    return s;
}

static void copy_ui()
{
    int n = 0; const std::string code = make_code(&n);
    if (!n) { toast("All your settings are the defaults, so there's nothing to share."); return; }
    if (clip_set(code)) toast("Settings code copied (" + std::to_string(n) + " settings). Paste it in a message, a forum post or another PC's launcher.");
    else toast("Couldn't use the clipboard. Try again.");
}

// Applies a code. Returns how many settings changed; -1 = not a code for this game.
static int apply_code(const std::string& raw, int* skipped_out)
{
    std::string code;
    for (char c : raw) if (!isspace((unsigned char)c)) code += c;
    const std::string pre = prefix();
    const size_t at = code.find(pre);
    if (at == std::string::npos) return -1;
    std::string text;
    if (!unb64(code.substr(at + pre.size()), text)) return -1;
    int changed = 0, skip = 0;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p); if (e == std::string::npos) e = text.size();
        const std::string line = text.substr(p, e - p); p = e + 1;
        const size_t eq = line.find('='); if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        bool used = false;
        if (!skipped(k.c_str())) {
#ifdef SHARE_HAS_FOV
            if (k == "fov") { const int x = atoi(v.c_str()); if (x >= FOV_MIN && x <= FOV_MAX) { if (g_fov != x) changed++; g_fov = x; used = true; } }
#endif
            for (auto& s : g_set) {
                if (s.hidden || k != s.key) continue;
                for (size_t i = 0; i < s.choices.size(); i++)
                    if (v == s.choices[i].value) { if (s.sel != (int)i) changed++; s.sel = (int)i; used = true; }
            }
        }
        if (!used) skip++;
    }
    if (skipped_out) *skipped_out = skip;
    return changed;
}

static void paste_ui()
{
    const std::string clip = clip_get();
    if (clip.find(prefix()) == std::string::npos) {
        MessageBoxA(g_hw, ("Copy a settings code first (it starts with " + prefix() + "), then press Paste settings code.\n\n"
                           "Codes from the other Resistance ports don't work here.").c_str(), "Settings code", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (MessageBoxA(g_hw, "Use the settings from the code on the clipboard?\n\nOnly the options in the code change; the rest stay as they are. "
                          "Your current settings.ini is kept as settings.ini.bak_code.", "Settings code", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    CopyFileA(path_of("settings.ini").c_str(), path_of("settings.ini.bak_code").c_str(), FALSE);
    int skip = 0; const int n = apply_code(clip, &skip);
    if (n < 0) { toast("That settings code is damaged. Copy it again."); return; }
    save_settings();
    toast("Settings code applied: " + std::to_string(n) + " changed" +
          (skip ? ", " + std::to_string(skip) + " skipped (not in this version)." : "."));
}

} // namespace sharecode
