/* C1/C2/C33/C34/C7 pad source: R1's PC window rules on the CE window
 * (project/r1_ce_window.c), against OLD rsx_d3d12_backend.c's behaviour. */
#define R1_WINDOW_TEST 1
#include "../../r1_ce_window.c"

volatile long rsx_focus_paused;
volatile int g_ps3_host_paused;
volatile long g_ps3_host_pause_gen;
volatile long g_ps3_audio_mute_rt;
volatile long g_ps3_savedata_busy;
volatile int g_rfom_input_block;
volatile int g_port_user_quit;
int (*volatile r1_window_filter)(void*, unsigned, uintptr_t, intptr_t, intptr_t*);

static int s_polls, s_ak_calls, s_ak_last = -1;
void cellPad_poll(void) { ++s_polls; }
void cellPad_set_remap(cellPad_remap_fn fn) { (void)fn; }
void port_access_keys_focus(int focused) { ++s_ak_calls; s_ak_last = focused; }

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
    CHECK(wsend(WM_SYSKEYDOWN, VK_RETURN, 1 << 29, &r) == 0);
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
    free(src);
}

int main(int argc, char** argv)
{
    test_config();
    test_filter();
    test_focus();
    test_quit_timing();
    test_pads();
    test_tick();
    if (argc > 1) test_engine(argv[1]);
    else { fprintf(stderr, "FAIL no engine path\n"); ++fails; }
    if (fails) return 1;
    puts("r1_window: ok");
    return 0;
}
