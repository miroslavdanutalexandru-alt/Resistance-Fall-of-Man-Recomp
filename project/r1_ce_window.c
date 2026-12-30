/* r1_ce_window.c -- OLD R1's PC window rules (rsx_d3d12_backend.c, v200) on
 * the native CE Vulkan window. Linked into the interactive host only
 * (r1_bindings); the engine calls r1_window_filter first in its window proc
 * (CMakeLists.txt R1 hook), so the headless harness never sees any of this.
 *
 *   - WIN_ALT_MENU_FIX (default 1): a lone Alt / Alt+key never opens the
 *     hidden system menu (SC_KEYMENU), which stalled the pump.
 *   - WIN_ACCESS_HOTKEYS_FIX (default 1, port_access_keys.h): no Sticky /
 *     Filter / Toggle Keys pop-up while the game has the focus.
 *   - RSX_FOCUS_PAUSE (default 1) / RSX_FOCUS_MUTE (default = pause): pause
 *     and mute while the window is in the background or minimised.
 *   - RFOM_QUIT_PROMPT (default 1): F10, Esc held 1 s or Start held 1.5 s
 *     open the PC menu (r1_ce_pcmenu.inc; RFOM_MENU_PC=0: straight to
 *     "Quit to desktop?", Enter / A = yes, Esc / B = no). The X and
 *     Alt+F4 quit without asking. Either way the process first waits (up to
 *     30 s) for a save in progress. ESC_CLOSES=1 quits on Esc.
 *   - cellpad_menu_buttons: every host pad's buttons as XInput bits, for the
 *     prompts and the PC menus (rfom_pcextra.cpp), from CE's pad sweep.
 *   - V20, the window (OLD v133/v200): RSX_DISPLAY=borderless|fullscreen|1
 *     starts borderless (not with RSX_START_BACKGROUND); Alt+Enter toggles
 *     windowed / borderless and back to the same window rect (RSX_ALT_ENTER=0
 *     off); RSX_RESIZABLE=0 = no resize frame / maximise; RSX_MONITOR=<n>
 *     centres on monitor n (1 = primary); RSX_WINDOW_REMEMBER (default 1)
 *     keeps the windowed rect in window_pos.txt (ps3emu/port_pc_extras2.h). */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "cellPad.h"
#include "../ps3recomp/include/ps3emu/port_pc_extras.h"   /* pcx_ui_* (PORT_UI_SCALE) */
#include "../ps3recomp/include/ps3emu/port_pc_extras2.h"  /* pcx_winpos_* (RSX_WINDOW_REMEMBER) */
#ifndef R1_WINDOW_TEST
#include "port_access_keys.h"
#else
void port_access_keys_focus(int focused);
#endif

#define R1W_XA      0x1000
#define R1W_XB      0x2000
#define R1W_XX      0x4000
#define R1W_XY      0x8000
#define R1W_XSTART  0x0010
#define R1W_XBACK   0x0020
#define R1W_XLTHUMB 0x0040
#define R1W_XRTHUMB 0x0080
#define R1W_XLB     0x0100
#define R1W_XRB     0x0200
#define R1W_XUP     0x0001
#define R1W_XDOWN   0x0002
#define R1W_XLEFT   0x0004
#define R1W_XRIGHT  0x0008

extern volatile long rsx_focus_paused;      /* main.cpp: the frame clock stops draining the FIFO */
extern volatile int g_ps3_host_paused;       /* sys_ppu_thread.c: SPU polls nap while set */
extern volatile long g_ps3_host_pause_gen;   /* sys_ppu_thread.c: stall logs skip pauses */
extern volatile long g_ps3_audio_mute_rt;    /* cellAudio.c */
int ps3_savedata_busy(void);                 /* CE cellSaveData.c: saves in progress */
extern volatile int g_rfom_input_block;      /* r1_controls.inc: the game sees no input */
extern volatile int g_port_user_quit;        /* sysPrxForUser.c: a guest exit from now on is the player's */
extern int (*volatile r1_window_filter)(void*, unsigned, uintptr_t, intptr_t, intptr_t*);
extern volatile int g_rsx_display_reload;    /* rsx_draw_engine.c: the engine re-reads RSX_DISPLAY at its pump */
extern volatile long g_r1_shot_req;          /* r1_shot.h (engine): D7a, the next presented frame to a PNG */
/* the engine's eng_create_window (CMakeLists.txt R1 hooks): the windowed style and place */
extern unsigned long (*volatile r1_window_style)(unsigned long);
extern void (*volatile r1_window_place)(int* x, int* y, int* w, int* h);

/* rfom_pcextra.cpp: its menus, photo mode and controller-lost pause */
void (*volatile g_pc_ui_tick)(void* hwnd, int focused, int other_prompt);
int (*volatile g_pc_want_pause)(void);
void (*volatile g_pc_more_menu)(void);   /* the PC menu's "More PC Options" row */

static struct { int alt_menu_fix, focus_pause, focus_mute, quit_prompt, esc_closes,
                alt_enter, resizable, remember, screenshot; } s_cfg;
static HWND s_hwnd;
static volatile long s_app_active = 1;
static volatile long s_quit_req;      /* 1 = ask, 2 = quit now */
static volatile long s_quit_prompt;   /* the prompt is up: the game is paused */
static volatile long s_quitting;      /* never pause again: a save may need to finish */

static int env_int(const char* name, int fallback)
{
    const char* e = getenv(name);
    return e && *e ? atoi(e) : fallback;
}

static void r1w_config_load(void)
{
    const char* alt = getenv("WIN_ALT_MENU_FIX");
    s_cfg.alt_menu_fix = !(alt && *alt == '0');
    s_cfg.focus_pause = env_int("RSX_FOCUS_PAUSE", 1);
    s_cfg.focus_mute = env_int("RSX_FOCUS_MUTE", s_cfg.focus_pause);
    s_cfg.quit_prompt = env_int("RFOM_QUIT_PROMPT", 1);
    s_cfg.esc_closes = getenv("ESC_CLOSES") != NULL;
    { const char* e = getenv("RSX_ALT_ENTER"); s_cfg.alt_enter = !(e && *e == '0'); }
    { const char* e = getenv("RSX_RESIZABLE"); s_cfg.resizable = !(e && *e == '0'); }
    { const char* e = getenv("RSX_WINDOW_REMEMBER"); s_cfg.remember = !(e && *e == '0'); }
    { const char* e = getenv("RSX_SCREENSHOT"); s_cfg.screenshot = !(e && *e == '0'); }
}

/* ---- V20: the window (OLD rsx_d3d12_backend.c v133 / v200) ---- */
static int r1w_old_borderless(const char* dm)
{
    return dm && (!_stricmp(dm, "borderless") || !_stricmp(dm, "fullscreen") || !strcmp(dm, "1"));
}

/* What CE's engine is told at start: OLD's borderless values, never for a
 * background start (RSX_START_BACKGROUND=1/2 skipped it in OLD). */
static const char* r1w_start_display(const char* dm, const char* bg)
{
    if (bg && (bg[0] == '1' || bg[0] == '2')) return "windowed";
    return r1w_old_borderless(dm) ? "borderless" : "windowed";
}

static unsigned long r1w_window_style(unsigned long base)
{
    return s_cfg.resizable ? base : base & ~(unsigned long)(WS_THICKFRAME | WS_MAXIMIZEBOX);
}

/* window_pos.txt's key: RSX_WINDOW, RSX_MONITOR and "@dpi" (CE is always DPI aware) */
static void r1w_winpos_key(char* out, size_t n, const char* size, const char* mon)
{
    snprintf(out, n, "%s@%s@dpi", size && *size ? size : "-", mon && *mon ? mon : "0");
}

/* monitors: rcMonitor, the primary first (OLD pc_monitors). RSX_MONITOR=n in 1..count:
 * the w x h window centred on it, never above / left of it. */
static int r1w_monitor_centre(const RECT* mons, int count, int want, int w, int h, int* x, int* y)
{
    if (want <= 0 || want > count) return 0;
    const RECT m = mons[want - 1];
    *x = m.left + ((m.right - m.left) - w) / 2;
    *y = m.top + ((m.bottom - m.top) - h) / 2;
    if (*x < m.left) *x = m.left;
    if (*y < m.top) *y = m.top;
    return 1;
}

/* A saved rect is reused when it was saved for this key and its title bar is on a work area. */
static int r1w_winpos_usable(const char* line, const char* key, const int (*works)[4], int n, PcxWinPos* p)
{
    return pcx_winpos_parse(line, p) && pcx_winpos_same_base(p, key) && pcx_winpos_visible(p, works, n);
}

/* never while borderless, minimised, maximised or tiny */
static int r1w_winpos_line(const RECT* r, int borderless, int iconic, int zoomed, const char* key,
                           char* out, size_t n)
{
    if (borderless || iconic || zoomed) return 0;
    if (r->right - r->left < 160 || r->bottom - r->top < 100) return 0;
    PcxWinPos p = { r->left, r->top, r->right - r->left, r->bottom - r->top, "" };
    snprintf(p.base, sizeof p.base, "%s", key);
    pcx_winpos_format(&p, out, n);
    return 1;
}

typedef struct { int n; RECT mon[16]; int work[16][4]; } R1wMons;
static BOOL CALLBACK r1w_mon_cb(HMONITOR hm, HDC dc, LPRECT rc, LPARAM lp)
{
    R1wMons* m = (R1wMons*)lp;
    MONITORINFO mi;
    (void)dc; (void)rc;
    mi.cbSize = sizeof mi;
    if (m->n < 16 && GetMonitorInfoA(hm, &mi)) {
        const int i = m->n++;
        int slot = i;
        if (mi.dwFlags & MONITORINFOF_PRIMARY) {
            memmove(&m->mon[1], &m->mon[0], sizeof(RECT) * (size_t)i);
            slot = 0;
        }
        m->mon[slot] = mi.rcMonitor;
        m->work[i][0] = mi.rcWork.left; m->work[i][1] = mi.rcWork.top;
        m->work[i][2] = mi.rcWork.right; m->work[i][3] = mi.rcWork.bottom;
    }
    return TRUE;
}

static char s_winpos_key[48];

static void r1w_window_place(int* x, int* y, int* w, int* h)
{
    R1wMons m;
    memset(&m, 0, sizeof m);
    EnumDisplayMonitors(NULL, NULL, r1w_mon_cb, (LPARAM)&m);
    const char* mo = getenv("RSX_MONITOR");
    const int want = mo ? atoi(mo) : 0;
    if (want > 0) {
        if (r1w_monitor_centre(m.mon, m.n, want, *w, *h, x, y)) {
            const RECT r = m.mon[want - 1];
            fprintf(stderr, "[display] monitor %d of %d (%ldx%ld at %ld,%ld)\n", want, m.n,
                    r.right - r.left, r.bottom - r.top, r.left, r.top);
        } else fprintf(stderr, "[display] RSX_MONITOR=%d but only %d monitor(s) -- using the default\n", want, m.n);
    }
    FILE* f;
    if (s_cfg.remember && (f = fopen("window_pos.txt", "r")) != NULL) {
        char line[96] = "";
        PcxWinPos p;
        if (!fgets(line, sizeof line, f)) line[0] = 0;
        fclose(f);
        if (r1w_winpos_usable(line, s_winpos_key, (const int (*)[4])m.work, m.n, &p)) {
            /* keep the whole window on the monitor it lands on */
            RECT saved = { p.x, p.y, p.x + p.w, p.y + p.h };
            MONITORINFO mi;
            mi.cbSize = sizeof mi;
            if (GetMonitorInfoA(MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST), &mi)) {
                const int wk[4] = { mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom };
                pcx_winpos_fit(&p, wk);
            }
            *x = p.x; *y = p.y; *w = p.w; *h = p.h;
            return;
        }
    }
    /* larger than the primary work area: its corner, so the title bar is on screen */
    if (*x == CW_USEDEFAULT) {
        RECT work;
        if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0) &&
            (*w > work.right - work.left || *h > work.bottom - work.top)) { *x = work.left; *y = work.top; }
    }
}

static int r1w_display_borderless(void) { return r1w_old_borderless(getenv("RSX_DISPLAY")); }

static void r1w_winpos_save(HWND hwnd)
{
    RECT r;
    char line[96];
    FILE* f;
    if (!s_cfg.remember || !hwnd || !GetWindowRect(hwnd, &r)) return;
    if (!r1w_winpos_line(&r, r1w_display_borderless(), IsIconic(hwnd), IsZoomed(hwnd), s_winpos_key, line, sizeof line))
        return;
    if ((f = fopen("window_pos.txt", "w")) != NULL) { fputs(line, f); fclose(f); }
}

/* Alt+Enter: CE's engine switches at its pump (eng_display_reload); back to
 * windowed, its SetWindowPos is moved to the rect the window had (WM_WINDOWPOSCHANGING). */
static RECT s_windowed_rect;
static int s_restore_rect;

static void r1w_toggle_display(HWND hwnd)
{
    const int to_bl = !r1w_display_borderless();
    if (to_bl) {
        RECT r;
        if (hwnd && GetWindowRect(hwnd, &r) && r.right > r.left && r.bottom > r.top) s_windowed_rect = r;
        s_restore_rect = 0;
    } else {
        s_restore_rect = s_windowed_rect.right > s_windowed_rect.left && s_windowed_rect.bottom > s_windowed_rect.top;
    }
    _putenv_s("RSX_DISPLAY", to_bl ? "borderless" : "windowed");
    g_rsx_display_reload = 1;
    fprintf(stderr, "[display] %s\n", to_bl ? "borderless fullscreen" : "windowed");
}

static void r1w_restore_pos(WINDOWPOS* wp)
{
    if (!s_restore_rect || r1w_display_borderless() || (wp->flags & (SWP_NOMOVE | SWP_NOSIZE))) return;
    s_restore_rect = 0;
    wp->x = s_windowed_rect.left; wp->y = s_windowed_rect.top;
    wp->cx = s_windowed_rect.right - s_windowed_rect.left;
    wp->cy = s_windowed_rect.bottom - s_windowed_rect.top;
}

/* main(), before the engine's window: RSX_DISPLAY as CE reads it, RSX_MONITOR's
 * monitor for a borderless start (CE's RSX_WINDOW_AT), the window_pos.txt key. */
static void r1w_display_init(void)
{
    r1w_winpos_key(s_winpos_key, sizeof s_winpos_key, getenv("RSX_WINDOW"), getenv("RSX_MONITOR"));
    const char* mo = getenv("RSX_MONITOR");
    const int want = mo ? atoi(mo) : 0;
    const char* at = getenv("RSX_WINDOW_AT");
    const int have_at = at && *at;
    _putenv_s("RSX_DISPLAY", r1w_start_display(getenv("RSX_DISPLAY"), getenv("RSX_START_BACKGROUND")));
    if (want > 0 && !have_at) {
        R1wMons m;
        int x, y;
        char v[32];
        memset(&m, 0, sizeof m);
        EnumDisplayMonitors(NULL, NULL, r1w_mon_cb, (LPARAM)&m);
        if (r1w_monitor_centre(m.mon, m.n, want, 0, 0, &x, &y)) {
            snprintf(v, sizeof v, "%d,%d", x, y);
            _putenv_s("RSX_WINDOW_AT", v);
        }
    }
}

/* ---- the pads, from CE's sweep: cellPad_set_remap sees every connected host
 * port, then r1_host_input (r1_input_callbacks.inc) ends the sweep ---- */
static unsigned s_sweep_bits;
static int s_sweep_any;
static volatile unsigned s_pad_bits;
static volatile long s_pad_any;
static volatile ULONGLONG s_pad_swept;

static unsigned r1w_xinput_bits(unsigned cell)
{
    static const struct { unsigned short cell, x; } map[] = {
        { CELL_PAD_CTRL_CROSS, R1W_XA }, { CELL_PAD_CTRL_CIRCLE, R1W_XB },
        { CELL_PAD_CTRL_SQUARE, R1W_XX }, { CELL_PAD_CTRL_TRIANGLE, R1W_XY },
        { CELL_PAD_CTRL_START, R1W_XSTART }, { CELL_PAD_CTRL_SELECT, R1W_XBACK },
        { CELL_PAD_CTRL_L3, R1W_XLTHUMB }, { CELL_PAD_CTRL_R3, R1W_XRTHUMB },
        { CELL_PAD_CTRL_L1, R1W_XLB }, { CELL_PAD_CTRL_R1, R1W_XRB },
        { CELL_PAD_CTRL_UP, R1W_XUP }, { CELL_PAD_CTRL_DOWN, R1W_XDOWN },
        { CELL_PAD_CTRL_LEFT, R1W_XLEFT }, { CELL_PAD_CTRL_RIGHT, R1W_XRIGHT },
    };
    unsigned x = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; ++i)
        if (cell & map[i].cell) x |= map[i].x;
    return x;
}

static int r1w_pad_remap(u32 port, int kind, u16* buttons, u8* l2, u8* r2)
{
    (void)port; (void)kind; (void)l2; (void)r2;
    s_sweep_bits |= r1w_xinput_bits(*buttons);
    s_sweep_any = 1;
    return 0;
}

/* Under CE's poll lock, once per sweep. */
void r1_pad_sweep_end(void)
{
    s_pad_bits = s_sweep_bits;
    s_pad_any = s_sweep_any;
    s_pad_swept = GetTickCount64();
    s_sweep_bits = 0;
    s_sweep_any = 0;
}

/* The game sweeps the pads itself while it runs; a sweep from here then
 * would take samples (the mouse's motion) it is owed. Only when it has not
 * for 100 ms -- paused, loading, a PC menu up -- sweep from here. */
unsigned cellpad_menu_buttons(int* any_connected)
{
    if (GetTickCount64() - s_pad_swept > 100) cellPad_poll();
    if (any_connected) *any_connected = (int)s_pad_any;
    return s_pad_bits;
}

/* ---- the engine window's messages ---- */
static int r1w_on_close(void)
{
    static volatile long closing;
    if (!InterlockedExchange(&closing, 1)) {
        InterlockedExchange(&s_quit_req, 2);
        if (s_hwnd) ShowWindow(s_hwnd, SW_HIDE);
        ClipCursor(NULL);
    }
    return 1;
}

static int r1w_filter(void* hwnd, unsigned msg, uintptr_t wp, intptr_t lp, intptr_t* result)
{
    s_hwnd = (HWND)hwnd;
    switch (msg) {
    case WM_SYSKEYDOWN:
        if (wp == VK_F10 && !(GetKeyState(VK_CONTROL) & 0x8000)) {   /* Ctrl+F10 is a debug key */
            if (!(lp & (1 << 30))) InterlockedCompareExchange(&s_quit_req, 1, 0);
            *result = 0;
            return 1;
        }
        if (wp == VK_RETURN && (lp & (1 << 29)) && s_cfg.alt_enter) {   /* V20: Alt+Enter */
            if (!(lp & (1 << 30))) r1w_toggle_display((HWND)hwnd);
            *result = 0;
            return 1;
        }
        return 0;
    case WM_SYSCHAR:
        if (wp == VK_RETURN) { *result = 0; return 1; }   /* no "ding" on Alt+Enter */
        return 0;
    case WM_WINDOWPOSCHANGING:
        if (lp) r1w_restore_pos((WINDOWPOS*)lp);
        return 0;
    case WM_EXITSIZEMOVE:
        r1w_winpos_save((HWND)hwnd);
        return 0;
    case WM_SYSKEYUP:
        if (wp == VK_SNAPSHOT && s_cfg.screenshot) {   /* D7a: Alt+PrtScn (OLD) */
            InterlockedExchange(&g_r1_shot_req, 1);
            *result = 0;
            return 1;
        }
        if (wp == VK_F10) { *result = 0; return 1; }   /* F10 would open the (absent) menu bar */
        return 0;
    case WM_SYSCOMMAND:
        /* SC_KEYMENU is the keyboard's way in (the mouse's is SC_MOUSEMENU);
         * Alt+F4 (SC_CLOSE) is not affected. */
        if (s_cfg.alt_menu_fix && (wp & 0xFFF0) == SC_KEYMENU) { *result = 0; return 1; }
        return 0;
    case WM_ACTIVATEAPP:
        s_app_active = wp != 0;
        port_access_keys_focus(wp != 0);
        if (!wp) ClipCursor(NULL);
        return 0;   /* the engine's mouse code still sees it */
    case WM_KEYDOWN:
        if (wp == VK_F12 && s_cfg.screenshot && !(GetKeyState(VK_CONTROL) & 0x8000) && !(lp & (1 << 30)))
            InterlockedExchange(&g_r1_shot_req, 1);   /* D7a: F12 (OLD), a fresh press without Ctrl */
        if (wp == VK_ESCAPE && s_cfg.esc_closes) InterlockedExchange(&s_quit_req, 2);
        return 0;
    case WM_KEYUP:
        if (wp == VK_SNAPSHOT && s_cfg.screenshot) InterlockedExchange(&g_r1_shot_req, 1);   /* PrtScn only sends key-up */
        return 0;
    case WM_CLOSE:
        r1w_winpos_save((HWND)hwnd);
        r1w_on_close();
        *result = 0;
        return 1;
    default:
        return 0;
    }
}

/* ---- pause and mute ---- */
static int r1w_background(int have_window, int app_active, int iconic)
{
    if (!have_window) return 0;
    return iconic || !app_active;
}

static void r1w_focus_update(void)
{
    const HWND hw = s_hwnd;
    const int bg = r1w_background(hw != NULL, (int)s_app_active, hw && IsIconic(hw));
    int (*want)(void) = g_pc_want_pause;
    const int xp = want && want();
    const long pause = !s_quitting && ((s_cfg.focus_pause && bg) || s_quit_prompt || xp);
    const long mute = s_quitting || (s_cfg.focus_mute && bg) || s_quit_prompt || xp;
    if (pause != rsx_focus_paused) {
        rsx_focus_paused = pause;
        g_ps3_host_paused = (int)pause;
        InterlockedIncrement(&g_ps3_host_pause_gen);
        fprintf(stderr, "[focus] %s\n", pause ? (s_quit_prompt ? "paused (quit prompt)"
                                                  : "paused (window in the background)") : "resumed");
    }
    if (mute != g_ps3_audio_mute_rt) g_ps3_audio_mute_rt = mute;
}

/* ---- quit ---- */
/* Wait until no save has run for 400 ms (at most 30 s), then end. */
static int r1w_save_settled(ULONGLONG now, ULONGLONG t0, ULONGLONG* idle_since)
{
    if (ps3_savedata_busy() > 0) *idle_since = 0;
    else if (!*idle_since) *idle_since = now;
    if (*idle_since && now - *idle_since >= 400) return 1;
    return now - t0 > 30000 ? 2 : 0;
}

static void r1w_quit_clean(const char* why)
{
    fprintf(stderr, "[quit] %s -- waiting for saves to finish\n", why);
    fflush(stderr);
    g_port_user_quit = 1;
    s_quitting = 1;
    rsx_focus_paused = 0;
    g_ps3_host_paused = 0;   /* let the game finish a save it is in the middle of */
    g_ps3_audio_mute_rt = 1;
    const ULONGLONG t0 = GetTickCount64();
    ULONGLONG idle_since = 0;
    int r;
    while (!(r = r1w_save_settled(GetTickCount64(), t0, &idle_since))) Sleep(20);
    if (r == 2) fprintf(stderr, "[quit] a save is still running after 30 s -- quitting anyway\n");
    fprintf(stderr, "[quit] clean exit\n");
    fflush(stdout); fflush(stderr); _flushall();
    ExitProcess(0);
}

#define R1W_KD(vk) ((GetAsyncKeyState(vk) & 0x8000) != 0)

static LRESULT CALLBACK r1w_prompt_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(18, 18, 20)); FillRect(dc, &rc, bg); DeleteObject(bg);
        HBRUSH fr = CreateSolidBrush(RGB(170, 40, 30)); FrameRect(dc, &rc, fr);
        RECT r2 = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
        FrameRect(dc, &r2, fr); DeleteObject(fr);
        SetBkMode(dc, TRANSPARENT);
        const int H = rc.bottom - rc.top;
        HFONT f1 = CreateFontA(-(H * 30 / 100), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                               ANTIALIASED_QUALITY, 0, "Bahnschrift SemiBold");
        HFONT f2 = CreateFontA(-(H * 18 / 100), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                               ANTIALIASED_QUALITY, 0, "Bahnschrift");
        HGDIOBJ of = SelectObject(dc, f1);
        SetTextColor(dc, RGB(240, 240, 240));
        RECT t1 = { rc.left, rc.top + H * 12 / 100, rc.right, rc.top + H * 55 / 100 };
        DrawTextA(dc, "Quit to desktop?", -1, &t1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, f2);
        SetTextColor(dc, RGB(190, 190, 190));
        RECT t2 = { rc.left, rc.top + H * 55 / 100, rc.right, rc.top + H * 88 / 100 };
        DrawTextA(dc, "Enter / A = yes        Esc / B = no", -1, &t2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(f1); DeleteObject(f2);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int r1w_prompt_run(void)   /* 1 = quit */
{
    const HWND game = s_hwnd;
    static int reg;
    if (!reg) {
        WNDCLASSEXA wc = {0};
        reg = 1;
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = r1w_prompt_proc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "rfom_quit_prompt";
        RegisterClassExA(&wc);
    }
    RECT gr;
    if (!game || !GetWindowRect(game, &gr)) return 0;
    const int gw = gr.right - gr.left, gh = gr.bottom - gr.top;
    int w = gw * 36 / 100, h = gh * 16 / 100;
    if (w < 360) w = 360;
    if (h < 110) h = 110;
    if (w > 900) w = 900;
    if (h > 260) h = 260;
    HWND pw = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "rfom_quit_prompt", "Quit",
                              WS_POPUP, gr.left + (gw - w) / 2, gr.top + (gh - h) / 2, w, h, game, NULL,
                              GetModuleHandle(NULL), NULL);
    if (!pw) return 0;
    ShowWindow(pw, SW_SHOWNOACTIVATE);
    UpdateWindow(pw);
    fprintf(stderr, "[quit] prompt shown\n");
    int armed = 0, result = -1;   /* what opened it must be let go first */
    while (result < 0) {
        MSG m;
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
        Sleep(15);
        r1w_focus_update();
        if (s_quit_req == 2) { result = 1; break; }
        const unsigned xb = cellpad_menu_buttons(NULL);
        const HWND f = GetForegroundWindow();
        const int fg = f == game || f == pw;
        const int yes = fg && (R1W_KD(VK_RETURN) || R1W_KD('Y') || (xb & R1W_XA));
        const int no = fg && (R1W_KD(VK_ESCAPE) || R1W_KD('N') || R1W_KD(VK_BACK) || (xb & R1W_XB));
        if (!armed) {
            if (!yes && !no && !(xb & R1W_XSTART) && !R1W_KD(VK_F10)) armed = 1;
            continue;
        }
        if (yes) result = 1;
        else if (no) result = 0;
    }
    DestroyWindow(pw);
    if (!result) {   /* let go of Esc / B before the game sees input again */
        const ULONGLONG t0 = GetTickCount64();
        while ((R1W_KD(VK_ESCAPE) || R1W_KD(VK_BACK) || R1W_KD('N') || (cellpad_menu_buttons(NULL) & R1W_XB)) &&
               GetTickCount64() - t0 < 3000) Sleep(15);
        fprintf(stderr, "[quit] cancelled\n");
    }
    return result;
}

#include "r1_ce_pcmenu.inc"   /* V18: Resume / PC Options / Quit to Desktop (RFOM_MENU_PC=0 off) */

/* Esc held 1 s or Start held 1.5 s while the window is in front asks to quit. */
static int r1w_hold_due(ULONGLONG now, int esc, int start, ULONGLONG* esc_t, ULONGLONG* start_t)
{
    if (esc) { if (!*esc_t) *esc_t = now; } else *esc_t = 0;
    if (start) { if (!*start_t) *start_t = now; } else *start_t = 0;
    return (*esc_t && now - *esc_t >= 1000) || (*start_t && now - *start_t >= 1500);
}

/* One quit-thread step without the prompt: hold detection, the PC UI (rfom_pcextra ui_tick:
 * movie skip, controller-lost pause, F9 / photo mode), then pause and mute from all of it. */
static void r1w_tick(ULONGLONG now, int fg, unsigned xb, int esc, ULONGLONG* esc_t, ULONGLONG* start_t)
{
    if (s_cfg.quit_prompt && r1w_hold_due(now, fg && esc, fg && (xb & R1W_XSTART), esc_t, start_t))
        InterlockedCompareExchange(&s_quit_req, 1, 0);
    { void (*tick)(void*, int, int) = g_pc_ui_tick; if (tick) tick(s_hwnd, fg, (int)s_quit_prompt); }
    r1w_focus_update();
}

static DWORD WINAPI r1w_quit_thread(LPVOID unused)
{
    (void)unused;
    ULONGLONG esc_t = 0, start_t = 0;
    for (;;) {
        Sleep(30);
        if (s_quit_req == 2) r1w_quit_clean("window closed");
        const int fg = s_hwnd && GetForegroundWindow() == s_hwnd;
        r1w_tick(GetTickCount64(), fg, cellpad_menu_buttons(NULL), R1W_KD(VK_ESCAPE), &esc_t, &start_t);
        if (s_quit_req != 1) continue;
        if (!s_cfg.quit_prompt) { InterlockedCompareExchange(&s_quit_req, 0, 1); continue; }
        esc_t = start_t = 0;
        g_rfom_input_block = 1;
        s_quit_prompt = 1;
        r1w_focus_update();
        if (pm_enabled() ? pm_run() : r1w_prompt_run()) r1w_quit_clean("quit to desktop");
        InterlockedCompareExchange(&s_quit_req, 0, 1);
        s_quit_prompt = 0;
        g_rfom_input_block = 0;
        r1w_focus_update();
    }
}
#undef R1W_KD

void r1_install_window(void)
{
    r1w_config_load();
    r1w_display_init();
    r1_window_style = r1w_window_style;
    r1_window_place = r1w_window_place;
    cellPad_set_remap(r1w_pad_remap);
    r1_window_filter = r1w_filter;
    HANDLE t = CreateThread(NULL, 0, r1w_quit_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}
