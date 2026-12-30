/* C1/C2/C33/C34/C7 pad source: R1's PC window rules on the CE window
 * (project/r1_ce_window.c), against OLD rsx_d3d12_backend.c's behaviour. */
#define R1_WINDOW_TEST 1
#include "../../r1_ce_window.c"

volatile long rsx_focus_paused;
volatile int g_ps3_host_paused;
volatile long g_ps3_host_pause_gen;
volatile long g_ps3_audio_mute_rt;
static volatile long g_ps3_savedata_busy;
int ps3_savedata_busy(void) { return (int)g_ps3_savedata_busy; }
volatile int g_rfom_input_block;
volatile int g_port_user_quit;
int (*volatile r1_window_filter)(void*, unsigned, uintptr_t, intptr_t, intptr_t*);
volatile int g_rsx_display_reload;
volatile long g_r1_shot_req;
unsigned long (*volatile r1_window_style)(unsigned long);
void (*volatile r1_window_place)(int*, int*, int*, int*);

static int s_polls, s_ak_calls, s_ak_last = -1;
void cellPad_poll(void) { ++s_polls; }
void cellPad_set_remap(cellPad_remap_fn fn) { (void)fn; }
void port_access_keys_focus(int focused) { ++s_ak_calls; s_ak_last = focused; }

/* V18 PC menu: the live setters it calls */
static double s_sens_live = 1.0, s_fov_live, s_gun_live;
static char s_glyph_live[32] = "?";
double cellpad_mouse_sens(void) { return s_sens_live; }
void cellpad_set_mouse_sens(double s) { s_sens_live = s; }
void cellpad_set_glyph_pref(const char* v) { snprintf(s_glyph_live, sizeof s_glyph_live, "%s", v ? v : "(null)"); }
void rfom_fov_set_live(double deg) { s_fov_live = deg; }
void rfom_gunfov_set_live(double deg) { s_gun_live = deg; }

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static void env(const char* kv) { _putenv(kv); }

static int wsend(unsigned msg, uintptr_t wp, intptr_t lp, intptr_t* r)
{
    *r = 12345;
    return r1w_filter((void*)(uintptr_t)0x1000, msg, wp, lp, r);
}

static void reset_state(void)
{
    s_app_active = 1; s_quit_req = 0; s_quit_prompt = 0; s_quitting = 0;
    rsx_focus_paused = 0; g_ps3_host_paused = 0; g_ps3_host_pause_gen = 0; g_ps3_audio_mute_rt = 0;
    g_pc_want_pause = NULL;
}

static int want_yes(void) { return 1; }

static void test_config(void)
{
    env("WIN_ALT_MENU_FIX="); env("RSX_FOCUS_PAUSE="); env("RSX_FOCUS_MUTE=");
    env("RFOM_QUIT_PROMPT="); env("ESC_CLOSES=");
    r1w_config_load();
    CHECK(s_cfg.alt_menu_fix == 1 && s_cfg.focus_pause == 1 && s_cfg.focus_mute == 1);
    CHECK(s_cfg.quit_prompt == 1 && s_cfg.esc_closes == 0);
    env("RSX_FOCUS_PAUSE=0");   /* mute follows pause unless set */
    r1w_config_load();
    CHECK(s_cfg.focus_pause == 0 && s_cfg.focus_mute == 0);
    env("RSX_FOCUS_MUTE=1"); env("WIN_ALT_MENU_FIX=0"); env("RFOM_QUIT_PROMPT=0"); env("ESC_CLOSES=1");
    r1w_config_load();
    CHECK(s_cfg.focus_pause == 0 && s_cfg.focus_mute == 1);
    CHECK(s_cfg.alt_menu_fix == 0 && s_cfg.quit_prompt == 0 && s_cfg.esc_closes == 1);
}

static void test_filter(void)
{
    intptr_t r;
    env("WIN_ALT_MENU_FIX="); env("ESC_CLOSES="); env("RSX_FOCUS_PAUSE="); env("RSX_FOCUS_MUTE=");
    r1w_config_load();
    reset_state();
    /* C34: the keyboard's way into the system menu is swallowed; Alt+F4 and the mouse's are not */
    CHECK(wsend(WM_SYSCOMMAND, SC_KEYMENU, 0, &r) == 1 && r == 0);
    CHECK(wsend(WM_SYSCOMMAND, SC_KEYMENU | 3, 0, &r) == 1);
    CHECK(wsend(WM_SYSCOMMAND, SC_CLOSE, 0, &r) == 0);
    CHECK(wsend(WM_SYSCOMMAND, SC_MOUSEMENU, 0, &r) == 0);
    env("WIN_ALT_MENU_FIX=0"); r1w_config_load();
    CHECK(wsend(WM_SYSCOMMAND, SC_KEYMENU, 0, &r) == 0);
    env("WIN_ALT_MENU_FIX="); r1w_config_load();
    /* C1: F10 asks (fresh press only), its key-up never reaches the menu bar */
    CHECK(wsend(WM_SYSKEYDOWN, VK_F10, 1 << 30, &r) == 1 && s_quit_req == 0);
    CHECK(wsend(WM_SYSKEYDOWN, VK_F10, 0, &r) == 1 && r == 0 && s_quit_req == 1);
    CHECK(wsend(WM_SYSKEYUP, VK_F10, 0, &r) == 1);
    CHECK(wsend(WM_SYSKEYDOWN, 'A', 1 << 29, &r) == 0);
    CHECK(wsend(WM_SYSKEYUP, 'A', 0, &r) == 0);
    s_quit_req = 0;
    CHECK(wsend(WM_KEYDOWN, VK_ESCAPE, 0, &r) == 0 && s_quit_req == 0);
    env("ESC_CLOSES=1"); r1w_config_load();
    CHECK(wsend(WM_KEYDOWN, VK_ESCAPE, 0, &r) == 0 && s_quit_req == 2);
    env("ESC_CLOSES="); r1w_config_load();
    s_quit_req = 0;
    /* C33 + C2: activation reaches the access keys and the pause state, then the engine */
    s_ak_calls = 0;
    CHECK(wsend(WM_ACTIVATEAPP, 0, 0, &r) == 0 && s_app_active == 0 && s_ak_last == 0);
    CHECK(wsend(WM_ACTIVATEAPP, 1, 0, &r) == 0 && s_app_active == 1 && s_ak_last == 1 && s_ak_calls == 2);
    /* C1: the X / Alt+F4 quit now (after the save wait), once, keeping the window */
    CHECK(wsend(WM_CLOSE, 0, 0, &r) == 1 && r == 0 && s_quit_req == 2);
    s_quit_req = 0;
    CHECK(wsend(WM_CLOSE, 0, 0, &r) == 1 && s_quit_req == 0);
    CHECK(wsend(WM_PAINT, 0, 0, &r) == 0);
    CHECK(s_hwnd == (HWND)(uintptr_t)0x1000);
}

static void focus(long app_active, long prompt, int (*want)(void), long quitting)
{
    s_app_active = app_active; s_quit_prompt = prompt; g_pc_want_pause = want; s_quitting = quitting;
    r1w_focus_update();
}

static void test_focus(void)
{
    env("RSX_FOCUS_PAUSE="); env("RSX_FOCUS_MUTE="); r1w_config_load();
    reset_state();
    s_hwnd = NULL;   /* no window yet: never in the background */
    focus(0, 0, NULL, 0);
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 0);
    s_hwnd = (HWND)(uintptr_t)0x1000;
    focus(1, 0, NULL, 0);
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 0 && g_ps3_host_pause_gen == 0);
    focus(0, 0, NULL, 0);
    CHECK(rsx_focus_paused == 1 && g_ps3_host_paused == 1 && g_ps3_audio_mute_rt == 1 && g_ps3_host_pause_gen == 1);
    focus(0, 0, NULL, 0);
    CHECK(g_ps3_host_pause_gen == 1);   /* bumped only on a change */
    focus(1, 0, NULL, 0);
    CHECK(rsx_focus_paused == 0 && g_ps3_host_paused == 0 && g_ps3_audio_mute_rt == 0 && g_ps3_host_pause_gen == 2);
    focus(1, 1, NULL, 0);
    CHECK(rsx_focus_paused == 1 && g_ps3_audio_mute_rt == 1);
    focus(1, 0, want_yes, 0);
    CHECK(rsx_focus_paused == 1 && g_ps3_audio_mute_rt == 1);
    focus(0, 1, want_yes, 1);   /* quitting: never paused (a save may be running), always muted */
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 1);
    focus(1, 0, NULL, 1);       /* quitting in the foreground: still muted */
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 1);
    env("RSX_FOCUS_PAUSE=0"); r1w_config_load();
    reset_state();
    focus(0, 0, NULL, 0);
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 0);
    env("RSX_FOCUS_MUTE=1"); r1w_config_load();
    focus(0, 0, NULL, 0);
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 1);
    focus(1, 1, NULL, 0);   /* the prompt pauses whatever the settings */
    CHECK(rsx_focus_paused == 1 && g_ps3_audio_mute_rt == 1);
    env("RSX_FOCUS_PAUSE="); env("RSX_FOCUS_MUTE=");
    CHECK(r1w_background(1, 1, 1) == 1 && r1w_background(0, 0, 1) == 0 && r1w_background(1, 0, 0) == 1);
}

static void test_quit_timing(void)
{
    ULONGLONG idle = 0, e = 0, s = 0;
    g_ps3_savedata_busy = 1;
    CHECK(r1w_save_settled(1000, 1000, &idle) == 0 && idle == 0);
    g_ps3_savedata_busy = 0;
    CHECK(r1w_save_settled(1100, 1000, &idle) == 0 && idle == 1100);
    CHECK(r1w_save_settled(1499, 1000, &idle) == 0);
    CHECK(r1w_save_settled(1500, 1000, &idle) == 1);
    g_ps3_savedata_busy = 1;   /* a new save restarts the idle wait */
    CHECK(r1w_save_settled(1600, 1000, &idle) == 0 && idle == 0);
    CHECK(r1w_save_settled(31001, 1000, &idle) == 2);
    g_ps3_savedata_busy = 0;

    CHECK(!r1w_hold_due(100, 1, 0, &e, &s) && !r1w_hold_due(1099, 1, 0, &e, &s));
    CHECK(r1w_hold_due(1100, 1, 0, &e, &s));
    CHECK(!r1w_hold_due(1200, 0, 0, &e, &s) && e == 0);
    CHECK(!r1w_hold_due(2000, 0, 1, &e, &s) && !r1w_hold_due(3499, 0, 1, &e, &s));
    CHECK(r1w_hold_due(3500, 0, 1, &e, &s));
}

static void test_pads(void)
{
    u16 b;
    CHECK(r1w_xinput_bits(CELL_PAD_CTRL_CROSS) == R1W_XA && r1w_xinput_bits(CELL_PAD_CTRL_CIRCLE) == R1W_XB);
    CHECK(r1w_xinput_bits(CELL_PAD_CTRL_START) == R1W_XSTART && r1w_xinput_bits(CELL_PAD_CTRL_SELECT) == R1W_XBACK);
    CHECK(r1w_xinput_bits(CELL_PAD_CTRL_UP | CELL_PAD_CTRL_DOWN | CELL_PAD_CTRL_LEFT | CELL_PAD_CTRL_RIGHT) ==
          (R1W_XUP | R1W_XDOWN | R1W_XLEFT | R1W_XRIGHT));
    CHECK(r1w_xinput_bits(CELL_PAD_CTRL_L2 | CELL_PAD_CTRL_R2) == 0);
    /* two pads in one sweep are merged; the sweep's buttons are left as they are */
    b = CELL_PAD_CTRL_CROSS;
    CHECK(r1w_pad_remap(0, 0, &b, NULL, NULL) == 0 && b == CELL_PAD_CTRL_CROSS);
    b = CELL_PAD_CTRL_START;
    r1w_pad_remap(1, 0, &b, NULL, NULL);
    r1_pad_sweep_end();
    int any = -1;
    s_polls = 0;
    CHECK(cellpad_menu_buttons(&any) == (R1W_XA | R1W_XSTART) && any == 1 && s_polls == 0);
    r1_pad_sweep_end();   /* a sweep with no pad connected */
    CHECK(cellpad_menu_buttons(&any) == 0 && any == 0 && s_polls == 0);
    s_pad_swept = GetTickCount64() - 101;   /* the game stopped sweeping: sweep from here */
    cellpad_menu_buttons(NULL);
    CHECK(s_polls == 1);
}

static int s_ui_calls, s_ui_fg = -1, s_ui_prompt = -1, s_ui_want, s_ui_open;
static void* s_ui_hwnd;
static void fake_ui_tick(void* hwnd, int focused, int other_prompt)
{
    ++s_ui_calls; s_ui_hwnd = hwnd; s_ui_fg = focused; s_ui_prompt = other_prompt;
    if (s_ui_open) s_ui_want = 1;   /* the UI opens its overlay (F9 menu) inside the tick */
}
static int fake_want(void) { return s_ui_want; }

/* C6/C7: the PC UI runs every quit-thread step with the focus and prompt state, and the pause it asks
 * for (controller lost, F9 menu, photo mode) takes hold in that same step, game muted too */
static void test_tick(void)
{
    ULONGLONG e = 0, s = 0;
    env("RSX_FOCUS_PAUSE="); env("RSX_FOCUS_MUTE="); env("RFOM_QUIT_PROMPT="); r1w_config_load();
    reset_state();
    s_hwnd = (HWND)(uintptr_t)0x2000;
    g_pc_ui_tick = fake_ui_tick;
    g_pc_want_pause = fake_want;
    r1w_tick(100, 1, 0, 0, &e, &s);
    CHECK(s_ui_calls == 1 && s_ui_hwnd == (void*)(uintptr_t)0x2000 && s_ui_fg == 1 && s_ui_prompt == 0);
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 0);
    s_ui_open = 1;
    r1w_tick(130, 1, 0, 0, &e, &s);   /* the pause follows the overlay opened in this same tick */
    CHECK(s_ui_calls == 2 && rsx_focus_paused == 1 && g_ps3_host_paused == 1 && g_ps3_audio_mute_rt == 1);
    s_ui_want = s_ui_open = 0;
    s_app_active = 0;
    r1w_tick(160, 0, 0, 0, &e, &s);   /* in the background now: still paused, by the focus rule */
    CHECK(s_ui_fg == 0 && rsx_focus_paused == 1);
    s_app_active = 1;
    r1w_tick(190, 1, 0, 0, &e, &s);
    CHECK(rsx_focus_paused == 0 && g_ps3_audio_mute_rt == 0);
    /* Start held on the pad in front asks to quit; not from the background */
    r1w_tick(200, 0, R1W_XSTART, 0, &e, &s);
    r1w_tick(1800, 0, R1W_XSTART, 0, &e, &s);
    CHECK(s_quit_req == 0);
    r1w_tick(2000, 1, R1W_XSTART, 0, &e, &s);
    r1w_tick(3500, 1, R1W_XSTART, 0, &e, &s);
    CHECK(s_quit_req == 1);
    s_quit_req = 0; e = s = 0;
    env("RFOM_QUIT_PROMPT=0"); r1w_config_load();
    r1w_tick(4000, 1, 0, 1, &e, &s);
    r1w_tick(6000, 1, 0, 1, &e, &s);
    CHECK(s_quit_req == 0);
    env("RFOM_QUIT_PROMPT="); r1w_config_load();
    g_pc_ui_tick = NULL;   /* RFOM_CE_PC_UI=0 */
    r1w_tick(7000, 1, 0, 0, &e, &s);
    CHECK(s_ui_calls == 10);
    g_pc_want_pause = NULL;
}

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = (char*)calloc((size_t)n + 1, 1);
    if (s && fread(s, 1, (size_t)n, f) != (size_t)n) { free(s); s = NULL; }
    fclose(f);
    return s;
}

static int file_is(const char* path, const char* want)
{
    char* s = slurp(path);
    if (s) { char* w = s; for (char* r = s; *r; ++r) if (*r != '\r') *w++ = *r; *w = 0; }   /* text-mode writes */
    int ok = s && !strcmp(s, want);
    if (!ok) fprintf(stderr, "  %s = [%s]\n  want [%s]\n", path, s ? s : "(none)", want);
    free(s);
    return ok;
}

static void put(const char* path, const char* text)
{
    FILE* f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

static int s_prompt_ret, s_prompt_calls, s_more_calls;
static int fake_prompt(void) { ++s_prompt_calls; return s_prompt_ret; }
static void fake_more(void) { ++s_more_calls; }

static int env_is(const char* name, const char* want)
{
    const char* v = getenv(name);
    return want ? v && !strcmp(v, want) : !v;
}

/* V20: OLD rsx_d3d12_backend.c v133/v200's window options on the CE window */
static void test_v20(void)
{
    intptr_t r;
    char key[48], line[96];
    env("RSX_ALT_ENTER="); env("RSX_RESIZABLE="); env("RSX_WINDOW_REMEMBER=");
    r1w_config_load();
    CHECK(s_cfg.alt_enter == 1 && s_cfg.resizable == 1 && s_cfg.remember == 1);
    env("RSX_ALT_ENTER=0"); env("RSX_RESIZABLE=0"); env("RSX_WINDOW_REMEMBER=0");
    r1w_config_load();
    CHECK(s_cfg.alt_enter == 0 && s_cfg.resizable == 0 && s_cfg.remember == 0);
    /* RSX_RESIZABLE=0: no resize frame, no maximise box; the rest of WS_OVERLAPPEDWINDOW stays */
    CHECK(WS_OVERLAPPEDWINDOW == 0x00CF0000L);
    CHECK(r1w_window_style(0x00CF0000ul) == 0x00CA0000ul);
    env("RSX_RESIZABLE=1"); r1w_config_load();
    CHECK(r1w_window_style(0x00CF0000ul) == 0x00CF0000ul);
    env("RSX_ALT_ENTER="); env("RSX_RESIZABLE="); env("RSX_WINDOW_REMEMBER="); r1w_config_load();

    /* start mode: OLD's borderless values, not for a background start */
    CHECK(!strcmp(r1w_start_display("borderless", NULL), "borderless"));
    CHECK(!strcmp(r1w_start_display("FullScreen", NULL), "borderless"));
    CHECK(!strcmp(r1w_start_display("1", ""), "borderless"));
    CHECK(!strcmp(r1w_start_display("1", "0"), "borderless"));
    CHECK(!strcmp(r1w_start_display("windowed", NULL), "windowed"));
    CHECK(!strcmp(r1w_start_display("exclusive", NULL), "windowed"));
    CHECK(!strcmp(r1w_start_display("10", NULL), "windowed"));
    CHECK(!strcmp(r1w_start_display(NULL, NULL), "windowed"));
    CHECK(!strcmp(r1w_start_display("borderless", "1"), "windowed"));
    CHECK(!strcmp(r1w_start_display("borderless", "2"), "windowed"));

    /* window_pos.txt key and lines (OLD "%s@%s%s", always DPI aware here) */
    r1w_winpos_key(key, sizeof key, "1920x1080", "2");
    CHECK(!strcmp(key, "1920x1080@2@dpi"));
    r1w_winpos_key(key, sizeof key, "", NULL);
    CHECK(!strcmp(key, "-@0@dpi"));
    { const RECT ok = { 10, 20, 810, 620 }, small_w = { 0, 0, 159, 300 }, small_h = { 0, 0, 300, 99 },
                 edge = { 0, 0, 160, 100 };
      CHECK(r1w_winpos_line(&ok, 0, 0, 0, "k@0@dpi", line, sizeof line) && !strcmp(line, "10 20 800 600 k@0@dpi\n"));
      CHECK(!r1w_winpos_line(&ok, 1, 0, 0, "k", line, sizeof line));
      CHECK(!r1w_winpos_line(&ok, 0, 1, 0, "k", line, sizeof line));
      CHECK(!r1w_winpos_line(&ok, 0, 0, 1, "k", line, sizeof line));
      CHECK(!r1w_winpos_line(&small_w, 0, 0, 0, "k", line, sizeof line));
      CHECK(!r1w_winpos_line(&small_h, 0, 0, 0, "k", line, sizeof line));
      CHECK(r1w_winpos_line(&edge, 0, 0, 0, "k", line, sizeof line)); }
    { static const int works[2][4] = { { 0, 0, 1920, 1040 }, { 1920, 0, 4480, 1400 } };
      PcxWinPos p;
      CHECK(r1w_winpos_usable("32 32 1938 1127 1920x1080@0@dpi\n", "1920x1080@0@dpi", works, 2, &p) &&
            p.x == 32 && p.w == 1938 && p.h == 1127);
      CHECK(!r1w_winpos_usable("32 32 1938 1127 1920x1080@0@dpi\n", "1280x720@0@dpi", works, 2, &p));
      CHECK(r1w_winpos_usable("2000 10 800 600 k\n", "k", works, 2, &p));
      CHECK(!r1w_winpos_usable("2000 10 800 600 k\n", "k", works, 1, &p));
      CHECK(!r1w_winpos_usable("-5000 0 800 600 k\n", "k", works, 2, &p));
      CHECK(!r1w_winpos_usable("garbage", "k", works, 2, &p)); }

    /* RSX_MONITOR=n: centred on monitor n (1 = primary), never above / left of it */
    { const RECT mons[2] = { { 0, 0, 1920, 1080 }, { 1920, -200, 4480, 1240 } };
      int x = -1, y = -1;
      CHECK(r1w_monitor_centre(mons, 2, 2, 1280, 720, &x, &y) && x == 2560 && y == 160);
      CHECK(r1w_monitor_centre(mons, 2, 1, 1280, 720, &x, &y) && x == 320 && y == 180);
      CHECK(r1w_monitor_centre(mons, 2, 2, 3000, 1600, &x, &y) && x == 1920 && y == -200);
      x = y = 7;
      CHECK(!r1w_monitor_centre(mons, 2, 3, 1280, 720, &x, &y) && x == 7 && y == 7);
      CHECK(!r1w_monitor_centre(mons, 2, 0, 1280, 720, &x, &y));
      CHECK(!r1w_monitor_centre(mons, 2, -1, 1280, 720, &x, &y)); }

    /* start: RSX_DISPLAY for CE, the key, RSX_MONITOR -> RSX_WINDOW_AT only when unset */
    env("RSX_DISPLAY=fullscreen"); env("RSX_START_BACKGROUND="); env("RSX_WINDOW=1280x720");
    env("RSX_MONITOR="); env("RSX_WINDOW_AT=");
    r1w_display_init();
    CHECK(env_is("RSX_DISPLAY", "borderless") && !strcmp(s_winpos_key, "1280x720@0@dpi") && env_is("RSX_WINDOW_AT", NULL));
    env("RSX_DISPLAY=1"); env("RSX_START_BACKGROUND=2");
    r1w_display_init();
    CHECK(env_is("RSX_DISPLAY", "windowed"));
    env("RSX_START_BACKGROUND="); env("RSX_DISPLAY="); env("RSX_WINDOW="); env("RSX_MONITOR=99");
    r1w_display_init();
    CHECK(env_is("RSX_DISPLAY", "windowed") && !strcmp(s_winpos_key, "-@99@dpi") && env_is("RSX_WINDOW_AT", NULL));
    env("RSX_MONITOR=1");
    r1w_display_init();
    { const char* at = getenv("RSX_WINDOW_AT"); int x, y;
      RECT pr = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
      CHECK(at && sscanf(at, "%d,%d", &x, &y) == 2 && x == pr.right / 2 && y == pr.bottom / 2); }
    env("RSX_WINDOW_AT=5,5");
    r1w_display_init();
    CHECK(env_is("RSX_WINDOW_AT", "5,5"));
    env("RSX_WINDOW_AT="); env("RSX_MONITOR="); r1w_display_init();

    /* the windowed place: window_pos.txt for this key, else CE's default */
    { int x, y, w, h;
      RECT work;
      SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
      snprintf(line, sizeof line, "%ld %ld 800 600 -@0@dpi\n", work.left + 40, work.top + 30);
      put("window_pos.txt", line);
      x = y = CW_USEDEFAULT; w = 640; h = 480;
      r1w_window_place(&x, &y, &w, &h);
      CHECK(x == work.left + 40 && y == work.top + 30 && w == 800 && h == 600);
      snprintf(line, sizeof line, "%ld %ld 800 600 1280x720@0@dpi\n", work.left + 40, work.top + 30);
      put("window_pos.txt", line);
      x = y = CW_USEDEFAULT; w = 640; h = 480;
      r1w_window_place(&x, &y, &w, &h);
      CHECK(x == CW_USEDEFAULT && y == CW_USEDEFAULT && w == 640 && h == 480);
      /* pushed back inside the work area it lands on */
      snprintf(line, sizeof line, "%ld %ld 800 600 -@0@dpi\n", work.right - 600, work.top + 30);
      put("window_pos.txt", line);
      x = y = CW_USEDEFAULT; w = 640; h = 480;
      r1w_window_place(&x, &y, &w, &h);
      CHECK(x == work.right - 800 && y == work.top + 30 && w == 800 && h == 600);
      env("RSX_WINDOW_REMEMBER=0"); r1w_config_load();
      x = y = CW_USEDEFAULT; w = 640; h = 480;
      r1w_window_place(&x, &y, &w, &h);
      CHECK(x == CW_USEDEFAULT && w == 640);
      env("RSX_WINDOW_REMEMBER="); r1w_config_load();
      remove("window_pos.txt");
      /* bigger than the work area: its corner */
      x = y = CW_USEDEFAULT; w = work.right - work.left + 50; h = 300;
      r1w_window_place(&x, &y, &w, &h);
      CHECK(x == work.left && y == work.top);
      x = y = CW_USEDEFAULT; w = 640; h = 480;
      r1w_window_place(&x, &y, &w, &h);
      CHECK(x == CW_USEDEFAULT && y == CW_USEDEFAULT); }

    /* Alt+Enter: a fresh press flips RSX_DISPLAY and asks the engine to switch */
    env("RSX_DISPLAY=windowed");
    g_rsx_display_reload = 0;
    s_windowed_rect.left = 100; s_windowed_rect.top = 50; s_windowed_rect.right = 900; s_windowed_rect.bottom = 650;
    CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, (1 << 29) | (1 << 30), &r) == 1 && r == 0);
    CHECK(env_is("RSX_DISPLAY", "windowed") && g_rsx_display_reload == 0);
    CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, 0, &r) == 0 && env_is("RSX_DISPLAY", "windowed"));
    CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, 1 << 29, &r) == 1 && r == 0);
    CHECK(env_is("RSX_DISPLAY", "borderless") && g_rsx_display_reload == 1 && !s_restore_rect);
    { WINDOWPOS wp = { 0 };
      wp.x = 1; wp.y = 2; wp.cx = 3; wp.cy = 4;
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, (intptr_t)&wp, &r) == 0 && wp.x == 1 && wp.cx == 3);
      g_rsx_display_reload = 0;
      CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, 1 << 29, &r) == 1);
      CHECK(env_is("RSX_DISPLAY", "windowed") && g_rsx_display_reload == 1 && s_restore_rect);
      /* back to windowed: the engine's move / size becomes the rect it had */
      wp.flags = SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED;
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, (intptr_t)&wp, &r) == 0 && wp.x == 1 && s_restore_rect);
      wp.flags = SWP_NOSIZE;
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, (intptr_t)&wp, &r) == 0 && wp.x == 1 && s_restore_rect);
      wp.flags = SWP_FRAMECHANGED | SWP_SHOWWINDOW;
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, (intptr_t)&wp, &r) == 0);
      CHECK(wp.x == 100 && wp.y == 50 && wp.cx == 800 && wp.cy == 600 && !s_restore_rect);
      wp.x = 9;
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, (intptr_t)&wp, &r) == 0 && wp.x == 9);
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, 0, &r) == 0); }
    /* started borderless (no windowed rect yet): CE's own centred window */
    s_windowed_rect.left = s_windowed_rect.top = s_windowed_rect.right = s_windowed_rect.bottom = 0;
    env("RSX_DISPLAY=borderless");
    CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, 1 << 29, &r) == 1 && env_is("RSX_DISPLAY", "windowed") && !s_restore_rect);
    env("RSX_ALT_ENTER=0"); r1w_config_load();
    g_rsx_display_reload = 0;
    CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, 1 << 29, &r) == 0 && env_is("RSX_DISPLAY", "windowed") && !g_rsx_display_reload);
    env("RSX_ALT_ENTER="); r1w_config_load();
    CHECK(wsend(WM_SYSCHAR, VK_RETURN, 1 << 29, &r) == 1 && r == 0);
    CHECK(wsend(WM_SYSCHAR, 'a', 1 << 29, &r) == 0);
    CHECK(wsend(WM_EXITSIZEMOVE, 0, 0, &r) == 0);
    /* a pending windowed rect is not applied while borderless */
    env("RSX_DISPLAY=borderless"); s_restore_rect = 1;
    { WINDOWPOS wp = { 0 };
      wp.x = 7; wp.flags = SWP_SHOWWINDOW;
      CHECK(wsend(WM_WINDOWPOSCHANGING, 0, (intptr_t)&wp, &r) == 0 && wp.x == 7 && s_restore_rect); }
    s_restore_rect = 0;
    /* the save: only with RSX_WINDOW_REMEMBER on */
    { HWND w = CreateWindowExA(0, "STATIC", "t", WS_OVERLAPPEDWINDOW, 40, 30, 800, 600, NULL, NULL, NULL, NULL);
      CHECK(w != NULL);
      env("RSX_DISPLAY=windowed"); remove("window_pos.txt");
      env("RSX_WINDOW_REMEMBER=0"); r1w_config_load(); r1w_winpos_save(w);
      CHECK(GetFileAttributesA("window_pos.txt") == INVALID_FILE_ATTRIBUTES);
      env("RSX_WINDOW_REMEMBER="); r1w_config_load(); r1w_winpos_save(w);
      CHECK(GetFileAttributesA("window_pos.txt") != INVALID_FILE_ATTRIBUTES);
      remove("window_pos.txt");
      if (w) DestroyWindow(w); }
    env("RSX_DISPLAY="); env("RSX_WINDOW=");
}

/* D7a: OLD's screenshot keys (rsx_d3d12_backend.c 2007-2030): F12 (a fresh press, no Ctrl), PrtScn
 * (key-up only), Alt+PrtScn (SYSKEYUP, eaten); RSX_SCREENSHOT=0 = none */
static void ctrl_held(int on)
{
    BYTE ks[256];
    GetKeyboardState(ks);
    ks[VK_CONTROL] = on ? 0x80 : 0; ks[VK_LCONTROL] = on ? 0x80 : 0;
    SetKeyboardState(ks);
}
static void test_shot_keys(void)
{
    intptr_t r;
    env("RSX_SCREENSHOT="); r1w_config_load();
    CHECK(s_cfg.screenshot == 1);
    ctrl_held(0);
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYDOWN, VK_F12, 1, &r) == 0 && g_r1_shot_req == 1);
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYDOWN, VK_F12, (intptr_t)1 << 30 | 1, &r) == 0 && g_r1_shot_req == 0);   /* auto-repeat */
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYDOWN, VK_F11, 1, &r) == 0 && g_r1_shot_req == 0);
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYUP, VK_F12, 1, &r) == 0 && g_r1_shot_req == 0);
    ctrl_held(1);
    CHECK((GetKeyState(VK_CONTROL) & 0x8000) != 0);
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYDOWN, VK_F12, 1, &r) == 0 && g_r1_shot_req == 0);   /* Ctrl+F12 is not a shot */
    ctrl_held(0);
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYUP, VK_SNAPSHOT, 0, &r) == 0 && g_r1_shot_req == 1);
    g_r1_shot_req = 0; CHECK(wsend(WM_KEYDOWN, VK_SNAPSHOT, 0, &r) == 0 && g_r1_shot_req == 0);
    g_r1_shot_req = 0; r = 7;
    CHECK(wsend(WM_SYSKEYUP, VK_SNAPSHOT, 0, &r) == 1 && r == 0 && g_r1_shot_req == 1);   /* Alt+PrtScn */
    g_r1_shot_req = 0; CHECK(wsend(WM_SYSKEYUP, VK_F10, 0, &r) == 1 && g_r1_shot_req == 0);
    env("RSX_SCREENSHOT=0"); r1w_config_load();
    CHECK(s_cfg.screenshot == 0);
    g_r1_shot_req = 0;
    CHECK(wsend(WM_KEYDOWN, VK_F12, 1, &r) == 0);
    CHECK(wsend(WM_KEYUP, VK_SNAPSHOT, 0, &r) == 0);
    CHECK(wsend(WM_SYSKEYUP, VK_SNAPSHOT, 0, &r) == 0);
    CHECK(g_r1_shot_req == 0);
    env("RSX_SCREENSHOT="); r1w_config_load();
}

/* V18: OLD rsx_pc_menu.inc's F10 PC menu on the CE window (r1_ce_pcmenu.inc) */
static void test_pcmenu(void)
{
    char tmp[MAX_PATH], dir[MAX_PATH], old[MAX_PATH];
    GetCurrentDirectoryA(MAX_PATH, old);
    GetTempPathA(MAX_PATH, tmp);
    snprintf(dir, sizeof dir, "%sr1_pcmenu_%lu", tmp, GetCurrentProcessId());
    CreateDirectoryA(dir, NULL);
    CHECK(SetCurrentDirectoryA(dir));

    /* pm_file_set: the first matching line is replaced (blanks / case ignored), repeats dropped,
     * appended when missing, "" removes it, a header only on a new file, no temp file left */
    put("a.txt", "x=1\n  KEY=old\ny=2\nkey=dup\n");
    CHECK(pm_file_set("a.txt", "key=", "key=new", NULL));
    CHECK(file_is("a.txt", "x=1\nkey=new\ny=2\n"));
    CHECK(pm_file_set("a.txt", "z=", "z=3", "HDR"));
    CHECK(file_is("a.txt", "x=1\nkey=new\ny=2\nz=3\n"));
    CHECK(pm_file_set("a.txt", "key=", "", NULL));
    CHECK(file_is("a.txt", "x=1\ny=2\nz=3\n"));
    CHECK(pm_file_set("none.txt", "k=", "", NULL) == 1 && GetFileAttributesA("none.txt") == INVALID_FILE_ATTRIBUTES);
    CHECK(pm_file_set("new.bat", "set \"A=", "set \"A=1\"", "@echo off"));
    CHECK(file_is("new.bat", "@echo off\nset \"A=1\"\n"));
    CHECK(GetFileAttributesA("a.txt.pcmenu.tmp") == INVALID_FILE_ATTRIBUTES);

    /* the options: the running value from the env, the saved one from settings.ini, a hand value kept */
    put("settings.ini", "fps=90\nfov=100\n");
    put("controls.txt", "# c\n  mouse_sensitivity = 1.50\nfoo = 1\n");
    env("CHILD_RFOM_FPS="); env("RFOM_FPS=60"); env("RSX_FSR="); env("RFOM_FOV=95"); env("RFOM_GUN_FOV=");
    env("RFOM_PAD_GLYPHS=");
    s_sens_live = 1.0;
    CHECK(rfom_pm_rows() == 6);
    char t[64], v[64];
    rfom_pm_row(PM_FPS, t, sizeof t, v, sizeof v);
    CHECK(!strcmp(t, "Frame rate") && !strcmp(v, "90 (restart)"));
    CHECK(s_pm[PM_FPS].run == 4 && s_pm[PM_FPS].sel == 7);
    rfom_pm_row(PM_FSR, t, sizeof t, v, sizeof v);
    CHECK(!strcmp(v, "Off  (PS3 original)"));
    rfom_pm_row(PM_SENS, t, sizeof t, v, sizeof v);
    CHECK(!strcmp(t, "Mouse sensitivity") && !strcmp(v, "1.50x"));   /* controls.txt over the pad code */
    rfom_pm_row(PM_FOV, t, sizeof t, v, sizeof v);
    CHECK(!strcmp(v, "100") && s_pm[PM_FOV].n == 6 && !strcmp(s_pm[PM_FOV].ch[5].value, "95"));
    rfom_pm_row(PM_GUNFOV, t, sizeof t, v, sizeof v);
    CHECK(!strcmp(v, "50  (PS3 original)"));
    rfom_pm_row(6, t, sizeof t, v, sizeof v);
    CHECK(!t[0] && !v[0]);

    /* changes: written to the launcher's files, the live ones applied at once */
    rfom_pm_change(PM_FOV, 1);
    CHECK(s_fov_live == 110.0);
    CHECK(file_is("settings.ini", "fps=90\nfov=110\n"));
    CHECK(file_is("settings.bat", "@echo off\nset \"RFOM_FOV=110\"\n"));
    rfom_pm_change(PM_GUNFOV, -5);   /* any step is one choice, wrapping */
    CHECK(s_gun_live == 80.0 && file_is("settings.ini", "fps=90\nfov=110\ngunfov=80\n"));
    rfom_pm_change(PM_PROMPTS, 2);
    CHECK(!strcmp(s_glyph_live, "keys"));
    rfom_pm_change(PM_PROMPTS, -1);
    CHECK(!strcmp(s_glyph_live, ""));   /* Auto: the line leaves settings.bat */
    CHECK(file_is("settings.bat", "@echo off\nset \"RFOM_FOV=110\"\nset \"RFOM_GUN_FOV=80\"\n"));
    rfom_pm_change(PM_FPS, 0);   /* no step */
    CHECK(s_pm[PM_FPS].sel == 7);
    rfom_pm_change(PM_FPS, 1);
    rfom_pm_row(PM_FPS, t, sizeof t, v, sizeof v);
    CHECK(!strcmp(v, "120 (restart)") && file_is("settings.ini", "fps=120\nfov=110\ngunfov=80\npadglyphs=\n"));
    /* sensitivity: 0.05 steps from the rounded value, 0.1..4.0, into controls.txt */
    s_pm_sens = 1.53;
    rfom_pm_change(PM_SENS, 1);
    CHECK(fabs(s_pm_sens - 1.60) < 1e-9 && fabs(s_sens_live - 1.60) < 1e-9);
    CHECK(file_is("controls.txt", "# c\nmouse_sensitivity = 1.60\nfoo = 1\n"));
    s_pm_sens = 4.0;
    rfom_pm_change(PM_SENS, 1);
    CHECK(s_pm_sens == 4.0 && fabs(s_sens_live - 1.60) < 1e-9);   /* at the end: nothing written */
    s_pm_sens = 0.12;
    rfom_pm_change(PM_SENS, -1);
    CHECK(fabs(s_pm_sens - 0.1) < 1e-9);

    /* input: CE's pad bits and the stick as OLD's XInput, repeat after 400 ms then every 110 ms */
    CHECK(pm_pad_bits(R1W_XA, 0) == PM_YES && pm_pad_bits(R1W_XB, 0) == PM_NO);
    CHECK(pm_pad_bits(R1W_XSTART, 0) == PM_CLOSE && pm_pad_bits(R1W_XBACK, 0) == PM_CLOSE);
    CHECK(pm_pad_bits(R1W_XUP | R1W_XDOWN | R1W_XLEFT | R1W_XRIGHT, 0) == (PM_UP | PM_DOWN | PM_LEFT | PM_RIGHT));
    CHECK(pm_pad_bits(R1W_XX | R1W_XY, PM_UP) == PM_UP);
    CHECK(pm_stick_bits(0, 20001) == PM_UP && pm_stick_bits(0, 20000) == 0 && pm_stick_bits(-20001, -20001) == (PM_LEFT | PM_DOWN));
    CHECK(pm_stick_bits(20001, 0) == PM_RIGHT);
    {
        int prev = 0; ULONGLONG rep = 0;
        CHECK(pm_edges_at(PM_UP, &prev, 1000, &rep) == PM_UP);
        CHECK(pm_edges_at(PM_UP, &prev, 1399, &rep) == 0);
        CHECK(pm_edges_at(PM_UP, &prev, 1400, &rep) == PM_UP);
        CHECK(pm_edges_at(PM_UP, &prev, 1509, &rep) == 0);
        CHECK(pm_edges_at(PM_UP, &prev, 1510, &rep) == PM_UP);
        CHECK(pm_edges_at(PM_UP | PM_YES, &prev, 1520, &rep) == PM_YES);
        CHECK(pm_edges_at(0, &prev, 1530, &rep) == 0 && rep == 0);
        CHECK(pm_edges_at(PM_YES, &prev, 5000, &rep) == PM_YES && pm_edges_at(PM_YES, &prev, 9000, &rep) == 0);
    }

    /* the pages: Resume / PC Options / [More PC Options] / Quit to Desktop */
    int armed = 1;
    s_pm_prompt = fake_prompt;
    g_pc_more_menu = NULL;
    s_pm_page = 0; s_pm_sel = 0;
    CHECK(pm_rows() == 3 && !strcmp(pm_label(2), "Quit to Desktop"));
    CHECK(pm_handle(NULL, PM_UP, 0, &armed) == -1 && s_pm_sel == 2);
    CHECK(pm_handle(NULL, PM_DOWN, 0, &armed) == -1 && s_pm_sel == 0);
    CHECK(pm_handle(NULL, PM_LEFT, 0, &armed) == -1 && s_pm_sel == 0 && s_pm_page == 0);
    CHECK(pm_handle(NULL, PM_YES, 0, &armed) == 0);              /* Resume */
    CHECK(pm_handle(NULL, PM_CLOSE, 0, &armed) == 0);
    CHECK(pm_handle(NULL, PM_NO, 0, &armed) == 0);
    s_pm_sel = 2; s_prompt_ret = 0; s_prompt_calls = 0;
    CHECK(pm_handle(NULL, PM_YES, 0, &armed) == -1 && s_prompt_calls == 1 && armed == 0 && s_pm_page == 0);
    s_prompt_ret = 1; armed = 1;
    CHECK(pm_handle(NULL, 0, 1, &armed) == 1 && s_prompt_calls == 2);   /* a click on Quit to Desktop */
    CHECK(pm_handle(NULL, 0, -1, &armed) == -1 && s_prompt_calls == 2); /* a right click on the main page */
    s_pm_sel = 1;
    CHECK(pm_handle(NULL, PM_YES, 0, &armed) == -1 && s_pm_page == 1 && s_pm_sel == 0);
    CHECK(pm_rows() == PM_COUNT + 1 && !strcmp(pm_label(PM_COUNT), "Back"));
    {
        char b[256];
        const int was = s_pm[PM_FPS].sel;
        CHECK(pm_handle(NULL, PM_LEFT, 0, &armed) == -1 && s_pm[PM_FPS].sel == was - 1);
        pm_value(PM_FPS, b, sizeof b);
        CHECK(!strcmp(b, "<   90 *   >"));
        CHECK(pm_handle(NULL, 0, -1, &armed) == -1 && s_pm[PM_FPS].sel == was - 2);   /* right click: back one */
        pm_value(PM_FPS, b, sizeof b);
        CHECK(!strcmp(b, "<   82 *   >"));
        pm_help(b, sizeof b);
        CHECK(strstr(b, "* Applies the next time the game starts.") != NULL);
        s_pm_sel = PM_SENS;
        pm_value(PM_SENS, b, sizeof b);
        CHECK(!strcmp(b, "<   0.10x   >"));
    }
    CHECK(pm_handle(NULL, PM_UP, 0, &armed) == -1 && s_pm_sel == PM_SENS - 1);
    s_pm_sel = PM_COUNT;
    CHECK(pm_handle(NULL, PM_RIGHT, 0, &armed) == -1 && s_pm_page == 1);   /* Back has no value */
    CHECK(pm_handle(NULL, PM_YES, 0, &armed) == -1 && s_pm_page == 0 && s_pm_sel == 1);
    s_pm_page = 1; s_pm_sel = 3;
    CHECK(pm_handle(NULL, PM_NO, 0, &armed) == -1 && s_pm_page == 0 && s_pm_sel == 1);
    s_pm_page = 1;
    CHECK(pm_handle(NULL, PM_CLOSE, 0, &armed) == 0);
    /* More PC Options (rfom_pcextra.cpp's F9 menu) once installed */
    g_pc_more_menu = fake_more;
    s_pm_page = 0; s_pm_sel = 2; s_prompt_calls = 0;
    CHECK(pm_rows() == 4 && !strcmp(pm_label(2), "More PC Options") && !strcmp(pm_label(3), "Quit to Desktop"));
    CHECK(pm_handle(NULL, PM_YES, 0, &armed) == 0 && s_more_calls == 1 && s_prompt_calls == 0);
    s_pm_sel = 3;
    CHECK(pm_handle(NULL, PM_YES, 0, &armed) == 1 && s_prompt_calls == 1);
    {
        char b[160];
        s_pm_sel = 3; pm_help(b, sizeof b);
        CHECK(!strncmp(b, "Waits for any save", 18));
        s_pm_sel = 2; pm_help(b, sizeof b);
        CHECK(!strncmp(b, "Key bindings", 12));
    }
    g_pc_more_menu = NULL;
    s_pm_prompt = r1w_prompt_run;

    SetCurrentDirectoryA(old);
    const char* files[] = { "a.txt", "new.bat", "settings.ini", "settings.bat", "controls.txt" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; ++i) {
        char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, files[i]); DeleteFileA(p);
    }
    RemoveDirectoryA(dir);
}

/* F10 & co.: the PC menu unless RFOM_MENU_PC=0 (then the quit prompt alone, as before) */
static void test_menu_switch(const char* mode, const char* window_src)
{
    CHECK(pm_enabled() == (strcmp(mode, "off") != 0));
    char* src = slurp(window_src);
    CHECK(src != NULL);
    if (src) {
        const char* thread = strstr(src, "static DWORD WINAPI r1w_quit_thread(LPVOID unused)");
        const char* call = thread ? strstr(thread, "if (pm_enabled() ? pm_run() : r1w_prompt_run()) r1w_quit_clean(\"quit to desktop\");") : NULL;
        CHECK(thread && call);
        free(src);
    }
}

/* V19: the More PC Options "UI scale" row in CE play; live for the menus and the F3 overlay / notifications */
static void test_uiscale(const char* window_src)
{
    _putenv_s("PORT_UI_SCALE", "");
    s_pc_ui_scale = -1;
    CHECK(pc_ui_scale_menu() == 100);
    CHECK(pcx_ui_scale_pct(pcx_ui_scale_parse(getenv("PORT_UI_SCALE")), 1440) == 125);   /* overlay auto */
    pc_ui_scale_set("150");
    CHECK(pc_ui_scale_menu() == 150);
    CHECK(getenv("PORT_UI_SCALE") && !strcmp(getenv("PORT_UI_SCALE"), "150"));
    CHECK(pcx_ui_scale_pct(pcx_ui_scale_parse(getenv("PORT_UI_SCALE")), 1080) == 150);
    pc_ui_scale_set("");   /* Auto */
    CHECK(pc_ui_scale_menu() == 100);
    CHECK(pcx_ui_scale_pct(pcx_ui_scale_parse(getenv("PORT_UI_SCALE")), 2160) == 150);
    char path[1024];
    snprintf(path, sizeof path, "%s", window_src);
    char* slash = strrchr(path, '/');
    CHECK(slash != NULL);
    if (!slash) return;
    snprintf(slash + 1, sizeof path - (size_t)(slash + 1 - path), "rfom_pcextra.cpp");
    char* src = slurp(path);
    CHECK(src != NULL);
    if (src) {
        const char* guard = strstr(src, "#if !defined(R1_NATIVE_CE_HOST) || defined(R1_CE_USER_PLAY)   /* CE play: r1_ce_pcmenu.inc (V19) */");
        const char* row = guard ? strstr(guard, "opt_add(L\"UI scale\"") : NULL;
        const char* end = guard ? strstr(guard, "#endif") : NULL;
        CHECK(row && end && row < end);
        const char* live = strstr(src, "static void live_uiscale(const std::string& v) { pc_ui_scale_set(v.c_str()); }");
        CHECK(live != NULL);
        free(src);
    }
}

static void test_engine(const char* path)
{
    char* src = slurp(path);
    CHECK(src != NULL);
    if (!src) return;
    const char* def = strstr(src, "int (*volatile r1_window_filter)(void*, unsigned, uintptr_t, intptr_t, intptr_t*);");
    const char* proc = strstr(src, "static LRESULT CALLBACK eng_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)");
    const char* call = strstr(src, "if (r1f && r1f(hwnd, msg, (uintptr_t)wp, (intptr_t)lp, &r1r)) return (LRESULT)r1r;");
    const char* mouse = proc ? strstr(proc, "rsx_host_mouse_message(hwnd, msg") : NULL;
    CHECK(def && proc && call && mouse);
    CHECK(def && proc && def < proc);
    CHECK(call && proc && mouse && proc < call && call < mouse);   /* first in the window proc */
    /* V20: the style / place hooks in eng_create_window, the style also for eng_display_reload */
    const char* create = strstr(src, "static HWND eng_create_window(u32 width, u32 height, const char* title)");
    const char* style = strstr(src, "#define WS_OVERLAPPEDWINDOW r1_ws_overlapped()");
    const char* place = strstr(src, "r1p(&r1x, &r1y, &r1w, &r1h);");
    const char* made = create ? strstr(create, "r1x, r1y, r1w, r1h,") : NULL;
    const char* encode = strstr(src, "#include \"rsx_vulkan_encode.inc\"");
    CHECK(create && style && place && made && encode);
    CHECK(style && create && place && made && encode && style < create && create < place && place < made &&
          style < encode);
    CHECK(!strstr(src, "CW_USEDEFAULT, CW_USEDEFAULT, wr.right"));
    free(src);
}

int main(int argc, char** argv)
{
    if (argc > 2 && !strcmp(argv[2], "off")) env("RFOM_MENU_PC=0");
    test_config();
    test_filter();
    test_focus();
    test_quit_timing();
    test_pads();
    test_tick();
    test_v20();
    test_shot_keys();
    test_pcmenu();
    test_menu_switch(argc > 2 ? argv[2] : "on", R1_WINDOW_SRC);
    test_uiscale(R1_WINDOW_SRC);
    if (argc > 1) test_engine(argv[1]);
    else { fprintf(stderr, "FAIL no engine path\n"); ++fails; }
    if (fails) return 1;
    puts("r1_window: ok");
    return 0;
}
