// ===========================================================================
// launcher_progress.inc -- progress window for updates and rebuilds (included by launcher_dist.inc; same file in
// every port).
//
// pg_run() starts a PowerShell script hidden with its output piped here and shows one dark window with a progress
// bar instead of a console window (Resistance3Port#54). It reads:
//   "@@UPDATE pct=<0..1000> <text>"   tools\update.ps1 (PORT_UPDATE_PROGRESS=1): download, unpack, install
//   "@@UPDATE fail <text>"            tools\update.ps1: why the update failed
//   "@@SETUP pct=<0..1000> eta=<s> idle=<s> <text>"   setup.ps1 (PORT_SETUP_PROGRESS=1, tools\installer\progress.ps1)
// Setup's share of the bar starts where the last @@UPDATE line left it. Other lines are shown small as details.
// Closing the window while the script runs only hides it (the script keeps going; the pipe must stay open).
// PORT_UPDATE_CONSOLE=1 = the old console window.
// ===========================================================================

static CRITICAL_SECTION g_pg_cs;
static HWND g_pg_hw = NULL;
static int g_pg_pct = -1, g_pg_base = 0;          // 0..1000, -1 = not known yet
static std::string g_pg_title, g_pg_status, g_pg_detail, g_pg_fail, g_pg_log;
static volatile LONG g_pg_done = 0;
static DWORD g_pg_code = 1;
static HANDLE g_pg_proc = NULL, g_pg_rd = NULL;
static RECT g_pg_btn_log = {}, g_pg_btn_close = {};
#define WM_PG_UPDATE (WM_APP + 41)

static bool pg_console_only() { char v[4]; return GetEnvironmentVariableA("PORT_UPDATE_CONSOLE", v, sizeof v) > 0 && v[0] != '0'; }

static void pg_line(std::string l)
{
    while (!l.empty() && (l.back() == ' ' || l.back() == '\t')) l.pop_back();
    size_t a = 0; while (a < l.size() && (l[a] == ' ' || l[a] == '\t')) a++;
    l.erase(0, a);
    if (l.empty()) return;
    EnterCriticalSection(&g_pg_cs);
    int p = 0, e = 0, i = 0, used = 0;
    if (!strncmp(l.c_str(), "@@UPDATE fail ", 14)) {
        g_pg_fail = l.substr(14);
    } else if (!strncmp(l.c_str(), "@@UPDATE ", 9)) {
        if (sscanf_s(l.c_str(), "@@UPDATE pct=%d %n", &p, &used) >= 1 && used > 0) {
            g_pg_pct = g_pg_base = (p < 0 ? 0 : p > 1000 ? 1000 : p);
            g_pg_status = l.substr(used);
        }
    } else if (!strncmp(l.c_str(), "@@SETUP ", 8)) {
        if (sscanf_s(l.c_str(), "@@SETUP pct=%d eta=%d idle=%d %n", &p, &e, &i, &used) >= 3 && used > 0) {
            p = p < 0 ? 0 : p > 1000 ? 1000 : p;
            g_pg_pct = g_pg_base + (int)((long long)p * (1000 - g_pg_base) / 1000);
            g_pg_status = l.substr(used);
        }
    } else {
        if (l.size() > 240) l = l.substr(0, 240) + "...";
        g_pg_detail = l;
    }
    LeaveCriticalSection(&g_pg_cs);
    if (g_pg_hw) PostMessageA(g_pg_hw, WM_PG_UPDATE, 0, 0);
}

static DWORD WINAPI pg_reader(LPVOID)
{
    std::string pend;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(g_pg_rd, buf, sizeof buf, &n, NULL) && n) {
        pend.append(buf, n);
        size_t a = 0;
        for (size_t i = 0; i < pend.size(); i++)
            if (pend[i] == '\n' || pend[i] == '\r') { if (i > a) pg_line(pend.substr(a, i - a)); a = i + 1; }
        pend.erase(0, a);
    }
    if (!pend.empty()) pg_line(pend);
    WaitForSingleObject(g_pg_proc, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(g_pg_proc, &code);
    g_pg_code = code;
    InterlockedExchange(&g_pg_done, 1);
    if (g_pg_hw) PostMessageA(g_pg_hw, WM_PG_UPDATE, 0, 0);
    return 0;
}

static int pg_dpi(HWND hw)
{
    typedef UINT (WINAPI *GetDpi)(HWND);
    static GetDpi f = (GetDpi)(void*)GetProcAddress(GetModuleHandleA("user32.dll"), "GetDpiForWindow");
    UINT d = (f && hw) ? f(hw) : 0;
    if (!d) { HDC dc = GetDC(NULL); d = GetDeviceCaps(dc, LOGPIXELSY); ReleaseDC(NULL, dc); }
    return d ? (int)d : 96;
}

static void pg_paint(HWND hw, HDC out)
{
    RECT rc; GetClientRect(hw, &rc);
    const int W = rc.right, H = rc.bottom, dpi = pg_dpi(hw);
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    HDC dc = CreateCompatibleDC(out);
    HBITMAP bm = CreateCompatibleBitmap(out, W, H);
    HGDIOBJ obm = SelectObject(dc, bm);
    HBRUSH bg = CreateSolidBrush(RGB(17, 18, 20));
    FillRect(dc, &rc, bg); DeleteObject(bg);
    RECT strip = { 0, 0, W, S(4) };
    HBRUSH acc = CreateSolidBrush(RGB(178, 34, 34));
    FillRect(dc, &strip, acc);
    SetBkMode(dc, TRANSPARENT);
    HFONT ft = CreateFontA(-S(20), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    HFONT fn = CreateFontA(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    HFONT fs = CreateFontA(-S(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    EnterCriticalSection(&g_pg_cs);
    const int pct = g_pg_pct;
    const bool done = g_pg_done != 0, failed = done && g_pg_code != 0;
    std::string title = g_pg_title, status = g_pg_status, detail = g_pg_detail, fail = g_pg_fail;
    LeaveCriticalSection(&g_pg_cs);
    const int m = S(24);
    RECT r = { m, S(20), W - m, S(52) };
    SelectObject(dc, ft); SetTextColor(dc, RGB(236, 236, 236));
    DrawTextA(dc, title.c_str(), -1, &r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (failed) {
        status = "It did not finish. " + (fail.empty() ? std::string("Nothing is lost: the launcher starts again.") : fail);
        detail = "Details: " + g_pg_log;
    } else if (status.empty()) status = "Starting ...";
    r = { m, S(60), W - m, S(104) };
    SelectObject(dc, fn); SetTextColor(dc, failed ? RGB(240, 120, 110) : RGB(200, 200, 205));
    DrawTextA(dc, status.c_str(), -1, &r, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
    // the bar
    RECT bar = { m, S(112), W - m, S(122) };
    HBRUSH trk = CreateSolidBrush(RGB(44, 46, 52));
    FillRect(dc, &bar, trk); DeleteObject(trk);
    RECT fill = bar;
    if (failed && pct < 0) fill.right = fill.left;
    else if (pct >= 0) fill.right = bar.left + (int)((long long)(bar.right - bar.left) * (failed ? pct : done ? 1000 : pct) / 1000);
    else {   // not known yet: a short block sliding along
        const int bw = (bar.right - bar.left) / 5, span = bar.right - bar.left - bw;
        const int t = (int)(GetTickCount() / 4 % (2 * span));
        fill.left = bar.left + (t < span ? t : 2 * span - t); fill.right = fill.left + bw;
    }
    FillRect(dc, &fill, acc);
    DeleteObject(acc);
    if (pct >= 0) {
        char pc[16]; snprintf(pc, sizeof pc, "%d%%", (done && !failed ? 1000 : pct) / 10);
        r = { m, S(128), W - m, S(148) };
        SelectObject(dc, fs); SetTextColor(dc, RGB(150, 150, 158));
        DrawTextA(dc, pc, -1, &r, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
    }
    r = { m, S(128), W - m - S(50), S(148) };
    SelectObject(dc, fs); SetTextColor(dc, RGB(120, 120, 128));
    DrawTextA(dc, detail.c_str(), -1, &r, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    g_pg_btn_log = g_pg_btn_close = RECT{};
    if (failed) {
        const int bh = S(30), bw = S(110), y = H - S(16) - bh;
        g_pg_btn_close = { W - m - bw, y, W - m, y + bh };
        g_pg_btn_log = { W - m - 2 * bw - S(10), y, W - m - bw - S(10), y + bh };
        SelectObject(dc, fn);
        const RECT* bs[2] = { &g_pg_btn_log, &g_pg_btn_close };
        const char* bt[2] = { "Open log", "Close" };
        for (int k = 0; k < 2; k++) {
            HBRUSH b = CreateSolidBrush(k ? RGB(178, 34, 34) : RGB(52, 54, 60));
            FillRect(dc, bs[k], b); DeleteObject(b);
            RECT tr = *bs[k]; SetTextColor(dc, RGB(240, 240, 240));
            DrawTextA(dc, bt[k], -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
    BitBlt(out, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, obm); DeleteObject(bm); DeleteDC(dc);
    DeleteObject(ft); DeleteObject(fn); DeleteObject(fs);
}

static LRESULT CALLBACK pg_proc(HWND hw, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PG_UPDATE: case WM_TIMER: InvalidateRect(hw, NULL, FALSE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(hw, &ps); pg_paint(hw, dc); EndPaint(hw, &ps); return 0; }
    case WM_LBUTTONUP: {
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        if (PtInRect(&g_pg_btn_log, p)) ShellExecuteA(hw, "open", (std::string(g_dir) + "\\" + g_pg_log).c_str(), NULL, NULL, SW_SHOWNORMAL);
        else if (PtInRect(&g_pg_btn_close, p)) DestroyWindow(hw);
        return 0;
    }
    case WM_CLOSE:
        if (!g_pg_done) {   // the script keeps running (it needs our end of the pipe): just hide the window
            if (MessageBoxA(hw, "This keeps running in the background and the launcher opens again when it is done.\n\nHide this window?",
                            g_pg_title.c_str(), MB_YESNO | MB_ICONINFORMATION) == IDYES) ShowWindow(hw, SW_HIDE);
            return 0;
        }
        DestroyWindow(hw); return 0;
    case WM_DESTROY: g_pg_hw = NULL; return 0;
    }
    return DefWindowProcA(hw, msg, wp, lp);
}

// Runs `cmdline` hidden (PORT_UPDATE_PROGRESS=1, PORT_SETUP_PROGRESS=1) and shows its progress. When it fails the
// window stays with "Open log" (`log_rel`, relative to g_dir) and "Close". Returns its exit code, -1 = could not start.
static int pg_run(const std::string& cmdline, const std::string& title, const char* log_rel)
{
    InitializeCriticalSection(&g_pg_cs);
    g_pg_title = title; g_pg_log = log_rel; g_pg_pct = -1; g_pg_base = 0; g_pg_done = 0; g_pg_code = 1;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE wr = NULL;
    if (!CreatePipe(&g_pg_rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(g_pg_rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    STARTUPINFOA si = { sizeof si };
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul; si.hStdOutput = wr; si.hStdError = wr;
    PROCESS_INFORMATION pi = {};
    std::vector<char> cl(cmdline.begin(), cmdline.end()); cl.push_back(0);
    char old_u[8] = "", old_s[8] = "";
    const bool had_u = GetEnvironmentVariableA("PORT_UPDATE_PROGRESS", old_u, sizeof old_u) > 0;
    const bool had_s = GetEnvironmentVariableA("PORT_SETUP_PROGRESS", old_s, sizeof old_s) > 0;
    SetEnvironmentVariableA("PORT_UPDATE_PROGRESS", "1");
    SetEnvironmentVariableA("PORT_SETUP_PROGRESS", "1");
    const BOOL ok = CreateProcessA(NULL, cl.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi);
    SetEnvironmentVariableA("PORT_UPDATE_PROGRESS", had_u ? old_u : NULL);
    SetEnvironmentVariableA("PORT_SETUP_PROGRESS", had_s ? old_s : NULL);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(g_pg_rd); g_pg_rd = NULL; return -1; }
    CloseHandle(pi.hThread);
    g_pg_proc = pi.hProcess;

    WNDCLASSA wc = {};
    wc.lpfnWndProc = pg_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
    wc.lpszClassName = "PortProgressWnd";
    RegisterClassA(&wc);
    const int dpi = pg_dpi(NULL), w = MulDiv(560, dpi, 96), h = MulDiv(230, dpi, 96);
    RECT wa; SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    g_pg_hw = CreateWindowExA(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2, w, h,
                              NULL, NULL, wc.hInstance, NULL);
    if (g_pg_hw) {
        BOOL on = TRUE;
        if (FAILED(DwmSetWindowAttribute(g_pg_hw, 20, &on, sizeof on))) DwmSetWindowAttribute(g_pg_hw, 19, &on, sizeof on);
        COLORREF cap = RGB(17, 18, 20);
        DwmSetWindowAttribute(g_pg_hw, 35, &cap, sizeof cap);
        ShowWindow(g_pg_hw, SW_SHOWNORMAL);
        SetTimer(g_pg_hw, 1, 50, NULL);
    }
    HANDLE th = CreateThread(NULL, 0, pg_reader, NULL, 0, NULL);
    MSG msg;
    while (g_pg_hw && GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg); DispatchMessageA(&msg);
        if (g_pg_done && g_pg_code == 0 && g_pg_hw) DestroyWindow(g_pg_hw);   // done: close at once
        else if (g_pg_done && g_pg_hw && !IsWindowVisible(g_pg_hw)) ShowWindow(g_pg_hw, SW_SHOWNORMAL);   // failed: show why
    }
    if (th) { WaitForSingleObject(th, INFINITE); CloseHandle(th); }   // no window: wait for the script itself
    CloseHandle(g_pg_rd); g_pg_rd = NULL;
    CloseHandle(g_pg_proc); g_pg_proc = NULL;
    return (int)g_pg_code;
}

// "Launcher.exe --update-progress" (a copy in %TEMP%, so the rebuild can replace Launcher.exe): runs the command in
// PORT_UPD_CMD for the port folder PORT_UPD_ROOT (set by dist_run_updater) with the progress window.
static int pg_update_main()
{
    char root[MAX_PATH] = "", title[256] = "";
    if (!GetEnvironmentVariableA("PORT_UPD_ROOT", root, sizeof root)) return 2;
    std::vector<char> cmd(32768);
    if (!GetEnvironmentVariableA("PORT_UPD_CMD", cmd.data(), (DWORD)cmd.size())) return 2;
    if (!GetEnvironmentVariableA("PORT_UPD_TITLE", title, sizeof title)) strcpy_s(title, "Updating the port");
    strcpy_s(g_dir, root);
    SetEnvironmentVariableA("PORT_UPD_CMD", NULL);
    const int code = pg_run(cmd.data(), title, "logs\\update.log");
    return code < 0 ? 4 : code;
}

// Copies this exe to %TEMP%\PortUpdater_<pid>.exe and starts it with --update-progress. Removes older copies.
static bool pg_start_update(const std::string& ps_cmd, const std::string& title)
{
    if (pg_console_only()) return false;
    char tmp[MAX_PATH], self[MAX_PATH];
    if (!GetTempPathA(MAX_PATH, tmp) || !GetModuleFileNameA(NULL, self, MAX_PATH)) return false;
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA((std::string(tmp) + "PortUpdater_*.exe").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do DeleteFileA((std::string(tmp) + fd.cFileName).c_str()); while (FindNextFileA(f, &fd));   // in use: stays
        FindClose(f);
    }
    const std::string copy = std::string(tmp) + "PortUpdater_" + std::to_string(GetCurrentProcessId()) + ".exe";
    if (!CopyFileA(self, copy.c_str(), FALSE)) return false;
    SetEnvironmentVariableA("PORT_UPD_ROOT", g_dir);
    SetEnvironmentVariableA("PORT_UPD_CMD", ps_cmd.c_str());
    SetEnvironmentVariableA("PORT_UPD_TITLE", title.c_str());
    std::string cl = "\"" + copy + "\" --update-progress";
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    std::vector<char> c(cl.begin(), cl.end()); c.push_back(0);
    const BOOL ok = CreateProcessA(NULL, c.data(), NULL, NULL, FALSE, 0, NULL, g_dir, &si, &pi);
    SetEnvironmentVariableA("PORT_UPD_CMD", NULL);
    if (!ok) { DeleteFileA(copy.c_str()); return false; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}
