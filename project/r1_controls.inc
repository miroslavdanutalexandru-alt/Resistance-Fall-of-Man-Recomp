static int pad_host_window_focused(void)
{
    HWND fg = GetForegroundWindow();
    if (!fg) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

/* Resistance port: PC shooter controls for port 0 (when no XInput pad).
 * Keyboard keys and mouse buttons map to PS3 buttons/sticks through
 * controls.txt (created with defaults on first run, next to run.bat); mouse
 * movement drives the right stick from raw input deltas collected by the
 * D3D12 window (g_kbm_mouse_dx/dy, g_kbm_wheel). While the game window has
 * focus the cursor is hidden and held in the window; F8 (configurable)
 * releases/recaptures it. PAD_NO_KEYBOARD=1 disables all of it. */
volatile long g_kbm_mouse_dx = 0, g_kbm_mouse_dy = 0, g_kbm_wheel = 0;
volatile int  g_kbm_capture = 1;          /* read by the window's WM_SETCURSOR */
void*         g_kbm_hwnd = NULL;          /* set by the window owner */

#include "r1_mouse_buttons.h"
/* Remaster: WEAPON1..WEAPON9 pick the Nth weapon the hero carries (in the
 * game's own next-weapon order), WEAPON_LAST the one held before (10). A press stores N here; project/stubs.cpp
 * (rfom_weapon_key_apply) takes it on the game thread. RFOM_WEAPON_KEYS=1
 * binds the number keys 1-9 to them, replacing what controls.txt puts there. */
volatile long g_rfom_weapon_req = 0;
static KbmBind s_kbm[96]; static int s_kbm_n = 0;
static double s_kbm_sens = 1.0, s_kbm_dz = 0.28, s_kbm_smooth = 0.03;
static int s_kbm_invert = 0, s_kbm_toggle_vk = VK_F8;
#define KBM_WHEEL_UP   0x1001
#define KBM_WHEEL_DOWN 0x1002

static int kbm_key(const char* k)
{
    static const struct { const char* n; int vk; } t[] = {
        {"SPACE",VK_SPACE},{"SHIFT",VK_SHIFT},{"LSHIFT",VK_LSHIFT},{"CTRL",VK_CONTROL},{"LCTRL",VK_LCONTROL},
        {"ALT",VK_MENU},{"TAB",VK_TAB},{"ENTER",VK_RETURN},{"ESC",VK_ESCAPE},{"BACKSPACE",VK_BACK},
        {"UP",VK_UP},{"DOWN",VK_DOWN},{"LEFT",VK_LEFT},{"RIGHT",VK_RIGHT},
        {"MOUSE1",VK_LBUTTON},{"MOUSE2",VK_RBUTTON},{"MOUSE3",VK_MBUTTON},{"MOUSE4",VK_XBUTTON1},{"MOUSE5",VK_XBUTTON2},
        {"WHEELUP",KBM_WHEEL_UP},{"WHEELDOWN",KBM_WHEEL_DOWN},
        {"F1",VK_F1},{"F2",VK_F2},{"F3",VK_F3},{"F4",VK_F4},{"F5",VK_F5},{"F6",VK_F6},{"F7",VK_F7},
        {"F8",VK_F8},{"F9",VK_F9},{"F10",VK_F10},{"F11",VK_F11},{"F12",VK_F12},
        /* v151: the rest of what the launcher's Controls window can bind */
        {"RSHIFT",VK_RSHIFT},{"RCTRL",VK_RCONTROL},{"CAPSLOCK",VK_CAPITAL},{"INSERT",VK_INSERT},{"DELETE",VK_DELETE},
        {"HOME",VK_HOME},{"END",VK_END},{"PGUP",VK_PRIOR},{"PGDN",VK_NEXT},
        {"NUM0",VK_NUMPAD0},{"NUM1",VK_NUMPAD1},{"NUM2",VK_NUMPAD2},{"NUM3",VK_NUMPAD3},{"NUM4",VK_NUMPAD4},
        {"NUM5",VK_NUMPAD5},{"NUM6",VK_NUMPAD6},{"NUM7",VK_NUMPAD7},{"NUM8",VK_NUMPAD8},{"NUM9",VK_NUMPAD9},
        {"GRAVE",VK_OEM_3},{"MINUS",VK_OEM_MINUS},{"EQUALS",VK_OEM_PLUS},{"LBRACKET",VK_OEM_4},{"RBRACKET",VK_OEM_6},
        {"BACKSLASH",VK_OEM_5},{"SEMICOLON",VK_OEM_1},{"APOSTROPHE",VK_OEM_7},{"COMMA",VK_OEM_COMMA},
        {"PERIOD",VK_OEM_PERIOD},{"SLASH",VK_OEM_2},
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (!_stricmp(k, t[i].n)) return t[i].vk;
    if (strlen(k) == 1) { char c = k[0]; if (c >= 'a' && c <= 'z') c -= 32;
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c; }
    return 0;
}
static int kbm_action(const char* a, u16* btn)
{
    static const struct { const char* n; int act; u16 btn; } t[] = {
        {"LS_UP",KA_LS_UP,0},{"LS_DOWN",KA_LS_DOWN,0},{"LS_LEFT",KA_LS_LEFT,0},{"LS_RIGHT",KA_LS_RIGHT,0},
        {"RS_UP",KA_RS_UP,0},{"RS_DOWN",KA_RS_DOWN,0},{"RS_LEFT",KA_RS_LEFT,0},{"RS_RIGHT",KA_RS_RIGHT,0},
        {"CROSS",KA_BTN,CELL_PAD_CTRL_CROSS},{"CIRCLE",KA_BTN,CELL_PAD_CTRL_CIRCLE},
        {"SQUARE",KA_BTN,CELL_PAD_CTRL_SQUARE},{"TRIANGLE",KA_BTN,CELL_PAD_CTRL_TRIANGLE},
        {"L1",KA_BTN,CELL_PAD_CTRL_L1},{"R1",KA_BTN,CELL_PAD_CTRL_R1},{"L2",KA_BTN,CELL_PAD_CTRL_L2},
        {"R2",KA_BTN,CELL_PAD_CTRL_R2},{"L3",KA_BTN,CELL_PAD_CTRL_L3},{"R3",KA_BTN,CELL_PAD_CTRL_R3},
        {"START",KA_BTN,CELL_PAD_CTRL_START},{"SELECT",KA_BTN,CELL_PAD_CTRL_SELECT},
        {"DPAD_UP",KA_BTN,CELL_PAD_CTRL_UP},{"DPAD_DOWN",KA_BTN,CELL_PAD_CTRL_DOWN},
        {"DPAD_LEFT",KA_BTN,CELL_PAD_CTRL_LEFT},{"DPAD_RIGHT",KA_BTN,CELL_PAD_CTRL_RIGHT},
        {"INTERACT",KA_INTERACT,0},
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (!_stricmp(a, t[i].n)) { *btn = t[i].btn; return t[i].act; }
    if (!_strnicmp(a, "WEAPON", 6) && a[6] >= '1' && a[6] <= '9' && !a[7]) { *btn = (u16)(a[6] - '0'); return KA_WEAPON; }
    if (!_stricmp(a, "WEAPON_LAST")) { *btn = 10; return KA_WEAPON; }   /* the weapon held before this one */
    return KA_NONE;
}

static const char* s_kbm_default =
    "# Resistance PC port -- keyboard & mouse controls.\n"
    "# Format:  KEY = ACTION   (one per line, # starts a comment)\n"
    "# KEYS:    A-Z 0-9 SPACE SHIFT CTRL ALT TAB ENTER ESC BACKSPACE UP DOWN LEFT RIGHT\n"
    "#          MOUSE1 (left) MOUSE2 (right) MOUSE3 (middle) MOUSE4 MOUSE5 WHEELUP WHEELDOWN F1-F12\n"
    "# ACTIONS: LS_UP LS_DOWN LS_LEFT LS_RIGHT (move)  RS_UP RS_DOWN RS_LEFT RS_RIGHT (look)\n"
    "#          CROSS CIRCLE SQUARE TRIANGLE L1 R1 L2 R2 L3 R3 START SELECT\n"
    "#          DPAD_UP DPAD_DOWN DPAD_LEFT DPAD_RIGHT\n"
    "#          WEAPON1-WEAPON9 (pick the 1st..9th weapon you carry)  WEAPON_LAST (the weapon you held before)\n"
    "# A key may be listed more than once to press several things.\n"
    "\n"
    "# Movement\n"
    "W = LS_UP\nS = LS_DOWN\nA = LS_LEFT\nD = LS_RIGHT\n"
    "\n"
    "# Shooting\n"
    "MOUSE1 = R1        # fire\n"
    "MOUSE3 = L1        # alternate fire\n"
    "MOUSE2 = R3        # zoom\n"
    "G = CIRCLE         # grenade\n"
    "\n"
    "# Actions\n"
    "SPACE = CROSS      # jump\n"
    "C = L2             # crouch\n"
    "SHIFT = L2\n"
    "R = SQUARE         # reload\n"
    "V = TRIANGLE       # melee\n"
    "F = INTERACT       # use switches, doors, vehicles...\n"
    "Q = R2             # weapon select\n"
    "\n"
    "# Weapon zoom / d-pad\n"
    "WHEELUP = DPAD_UP\nWHEELDOWN = DPAD_DOWN\n"
    "1 = DPAD_UP\n2 = DPAD_RIGHT\n3 = DPAD_DOWN\n4 = DPAD_LEFT\n"
    "UP = DPAD_UP\nDOWN = DPAD_DOWN\nLEFT = DPAD_LEFT\nRIGHT = DPAD_RIGHT\n"
    "\n"
    "# Menus\n"
    "ESC = START        # pause\n"
    "ENTER = START\n"
    "TAB = SELECT\n"
    "\n"
    "# Look with the arrow-free keys too (optional)\n"
    "I = RS_UP\nK = RS_DOWN\nJ = RS_LEFT\nL = RS_RIGHT\n"
    "\n"
    "# Mouse settings\n"
    "mouse_sensitivity = 1.0\n"
    "mouse_invert_y = 0\n"
    "mouse_deadzone = 0.28      # the game's own stick deadzone (raise if small moves do nothing)\n"
    "mouse_smoothing = 0.03     # seconds\n"
    "mouse_release_key = F8     # free / recapture the mouse cursor\n"
    "mouse_look = direct        # direct: the mouse turns the camera 1:1 on foot; stick: old stick emulation\n"
    "mouse_degrees_per_count = 0.05   # direct look speed (also x mouse_sensitivity)\n"
    "mouse_tank_sensitivity = 1.0     # tank turret: x the direct look speed\n";

/* Resistance port (v148/v149): direct mouse look. The game's look code
 * (game.elf func_002A4D14, project/stubs.cpp rfom_mouselook) adds mouse counts
 * straight to the player's yaw/pitch and cancels the turning the right stick
 * would have done. The stick is STILL fed from the mouse as before (v149):
 * the game reads it for more than the camera -- shaking off a grabbing
 * Menial is "waggle both sticks" -- so only its effect on the view goes.
 * Everything that does not run that look code (menus, vehicles, cutscenes)
 * keeps the stick emulation as it was. controls.txt:
 *   mouse_look = direct | stick
 *   mouse_degrees_per_count = 0.05   (x mouse_sensitivity) */
volatile long g_ml_mode = 1;                 /* 1 = direct */
volatile double g_ml_deg_per_count = 0.05;   /* already x mouse_sensitivity */
volatile int g_ml_invert_y = 0;
/* PC options (env, written to settings.bat by the launcher):
 *   PAD_MOUSE_SENS_Y=<x>   vertical mouse sensitivity relative to horizontal (default 1)
 *   PAD_DEADZONE=<0..0.9>  controller stick deadzone, radial (default: per-axis 0.24, as before)
 *   PAD_CURVE=<0.5..3>     stick response exponent past the deadzone (1 = linear)
 *   PAD_AIM_HOLD=1         zoom (R3; MOUSE2 on the keyboard) while held instead of the
 *                          game's click-to-toggle: letting go clicks R3 again if still zoomed */
volatile double g_ml_sens_y = 1.0;
static double s_pad_dz = -1.0, s_pad_curve = 1.0;
static int s_pad_aim_hold = 0, s_pad_feat_init = 0;
/* More PC options (ps3emu/port_pc_extras.h; the launcher and the PC menu write them):
 *   PAD_OUTER_DEADZONE=<0..50>   % of the stick's edge that already reads full deflection
 *   PAD_ANTI_DEADZONE=<0..50>    % the output jumps to just past the deadzone (games with their own deadzone)
 *   PAD_TRIGGER_DEADZONE=<0..90> % of trigger travel ignored
 *   PAD_TURN_BOOST=<deg/s>       extra turn speed while the right stick is held at the edge (not zoomed)
 *   PAD_CROUCH_MODE = game | toggle | hold   crouch (L2; see pad_hold_toggle). No PAD_SPRINT_MODE: this game
 *                                ends its own sprint (firing, stopping) and its state is not read back, so
 *                                taps sent for a held button would leave it inverted
 *   PAD_BACKGROUND_INPUT=auto|1|0  controllers while the window is in the background
 *                                  (auto: only when "Keep running" / "Mute only" keeps the game running) */
static double s_pad_outer = 0.0, s_pad_anti = 0.0;
static volatile int s_pad_trig_dz = 0, s_pad_turn_boost = 0, s_pad_crouch_mode = 0;
/* PORT_PAD_MODERN_AIM=1 (issue #36): radial ("modern", Halo MCC-style) aiming on the right stick.
 * The game turns each look axis on its own with a roughly squared response (func_0029ADF8:
 * rate ~ v*|v| per axis, no deadzone of its own), so diagonals are slow and bend toward the
 * axes. With this on the right stick gets a scaled radial deadzone (PORT_PAD_MODERN_DZ %,
 * default the usual 24%), PAD_OUTER_DEADZONE / PAD_ANTI_DEADZONE, the PORT_PAD_MODERN_CURVE
 * response (linear / classic = the game's own squared feel / exponent) and no squircle; each
 * axis is pre-shaped against the game's curve (pad_modern_aim, game exponent 2, override
 * PORT_PAD_MODERN_GAME_EXP) so the turn follows the stick's direction. */
static volatile int s_pad_modern_aim = 0;
static volatile double s_pad_modern_curve = 2.0, s_pad_modern_dz = -1.0, s_pad_modern_game = 2.0;
static volatile int s_pad_bg_mode = -1, s_pad_bg_run = 0;
/* PS3_ENTER_BUTTON=circle: keyboard Enter / Esc / Backspace keep meaning confirm / back in menus */
static u16 pad_kb_confirm(u16 m)
{
    static int enter = -1;
    if (enter < 0) enter = pcx_enter_button(getenv("PS3_ENTER_BUTTON"));
    return (u16)pcx_swap_confirm(m, CELL_PAD_CTRL_CROSS, CELL_PAD_CTRL_CIRCLE, enter);
}
#define PAD_CROUCH_BTN CELL_PAD_CTRL_L2   /* this game's crouch (controls.txt: C = L2) */
static void pad_feat_init(void)
{
    if (s_pad_feat_init) return;
    s_pad_feat_init = 1;
    const char* e;
    if ((e = getenv("PAD_MOUSE_SENS_Y")) && *e) { double v = atof(e); if (v >= 0.1 && v <= 4.0) g_ml_sens_y = v; }
    if ((e = getenv("PAD_DEADZONE")) && *e) { double v = atof(e); if (v >= 0.0 && v <= 0.9) s_pad_dz = v; }
    if ((e = getenv("PAD_CURVE")) && *e) { double v = atof(e); if (v >= 0.5 && v <= 3.0) { s_pad_curve = v; if (s_pad_dz < 0.0) s_pad_dz = 7849.0 / 32767.0; } }
    if ((e = getenv("PAD_AIM_HOLD")) && *e && *e != '0') s_pad_aim_hold = 1;
    s_pad_outer = pcx_parse_pct(getenv("PAD_OUTER_DEADZONE"), 0, 0, 50) / 100.0;
    s_pad_anti = pcx_parse_pct(getenv("PAD_ANTI_DEADZONE"), 0, 0, 50) / 100.0;
    s_pad_trig_dz = pcx_parse_pct(getenv("PAD_TRIGGER_DEADZONE"), 0, 0, 90);
    s_pad_turn_boost = pcx_parse_pct(getenv("PAD_TURN_BOOST"), 0, 0, 360);
    if ((e = getenv("PORT_PAD_MODERN_AIM")) && *e && *e != '0') s_pad_modern_aim = 1;
    if ((e = getenv("PORT_PAD_MODERN_GAME_EXP")) && *e) { double v = atof(e); if (v >= 1.0 && v <= 3.0) s_pad_modern_game = v; }
    s_pad_modern_curve = pad_modern_curve_parse(getenv("PORT_PAD_MODERN_CURVE"), s_pad_modern_game);
    if ((e = getenv("PORT_PAD_MODERN_DZ")) && *e) s_pad_modern_dz = pcx_parse_pct(e, 24, 0, 50) / 100.0;
    s_pad_crouch_mode = pcx_btn_mode(getenv("PAD_CROUCH_MODE"));
    s_pad_bg_mode = pcx_bg_mode(getenv("PAD_BACKGROUND_INPUT"));
    { const char* fp = getenv("RSX_FOCUS_PAUSE");   /* launcher "Keep running" or "Mute only": the game keeps running */
      s_pad_bg_run = fp && *fp == '0'; }
    if ((s_pad_outer > 0.0 || s_pad_anti > 0.0) && s_pad_dz < 0.0) s_pad_dz = 7849.0 / 32767.0;
    if (s_pad_outer > 0.0 || s_pad_anti > 0.0 || s_pad_trig_dz || s_pad_turn_boost || s_pad_crouch_mode || s_pad_bg_mode >= 0)
        printf("[controls] PC options: outer deadzone %.0f%%, anti-deadzone %.0f%%, trigger deadzone %d%%, turn boost %d deg/s, "
               "crouch %d (0 game, 1 toggle, 2 hold), background input %d\n", s_pad_outer * 100.0, s_pad_anti * 100.0,
               s_pad_trig_dz, s_pad_turn_boost, s_pad_crouch_mode, s_pad_bg_mode);
    printf("[controls] PC options: vertical mouse x%.2f, stick deadzone %s%.2f, curve %.2f, zoom %s\n", g_ml_sens_y,
           s_pad_dz < 0.0 ? "per-axis " : "radial ", s_pad_dz < 0.0 ? 7849.0 / 32767.0 : s_pad_dz, s_pad_curve,
           s_pad_aim_hold ? "hold" : "toggle (game)");
    if (s_pad_modern_aim)
        printf("[controls] modern (radial) stick aiming on: curve %.2f, deadzone %.0f%%, game exponent %.2f\n",
               s_pad_modern_curve, (s_pad_modern_dz >= 0.0 ? s_pad_modern_dz : 7849.0 / 32767.0) * 100.0, s_pad_modern_game);
}
/* Hold-to-zoom on top of the game's R3 toggle (pcx_aim_hold). `src` 0 keyboard, 1 controller; reset != 0
 * (menus) sends no clicks. Whenever R3 is up while the game is zoomed (stubs.cpp rfom_is_zoomed: the FOV it
 * set is narrowed) R3 is clicked for it, timed in game frames (g_rfom_play_frames) as well as ms, and clicked
 * again while the game stays zoomed (issue #37: the zoom stuck on when the game missed or ignored the clicks
 * for a few seconds, zoomed again by itself, the pause menu stayed open > 10 s, or the release was never
 * seen by this source -- keyboard <-> controller switch, focus loss). Only the source that drives port 0
 * clicks; none during scripted sequences (rfom_zoom_hold_blocked). PAD_AIM_HOLD_OLD=1: the old one-shot
 * click (40 ms after the release, 60 ms long, only within 0.5 s). */
extern int rfom_is_zoomed(void);
extern int rfom_zoom_hold_blocked(void);
extern volatile int g_rfom_input_kbm;
extern volatile double g_rfom_view_fov;
volatile unsigned long g_rfom_play_frames = 0;   /* stubs.cpp rfom_mouselook_pre: one per player per frame in play */
/* PAD_AIM_TEST_RX=<-127..127> / PAD_AIM_TEST_MX=<mouse counts per poll> (diagnostics): turn while the
 * PAD_AIM_TEST schedule runs (issue #37: zoom while rotating). */
static volatile int g_aimtest_on = 0;
static int g_aimtest_rx = 0, g_aimtest_mx = 0;
static u16 g_aimtest_btn = CELL_PAD_CTRL_R3;   /* PAD_AIM_TEST_BTN=start|select: the schedule presses that instead (issue #2) */
/* Issue #37: the game ignores an R3 (zoom) press while the right stick is deflected, so zoom (and the
 * hold mode's un-zoom click) did nothing while turning. PAD_AIM_CENTER=<play frames> (default 6, 0 = off)
 * centres the right stick the game reads for that many frames from each R3 press (capped at 250 ms so a
 * menu never holds it). Mouse look adds its turn directly, so mouse players keep turning. */
static int pad_aim_center_frames(void)
{
    static int n = -1;
    if (n < 0) { const char* e = getenv("PAD_AIM_CENTER"); n = (e && *e) ? atoi(e) : 6; if (n < 0) n = 0; if (n > 30) n = 30;
                 if (n) printf("[controls] zoom press centres the right stick for %d frame(s) (PAD_AIM_CENTER)\n", n); }
    return n;
}
static void pad_aim_center(u16* digital1, u16* rx, u16* ry)
{
    static int prev = 0; static unsigned long until_f = 0; static ULONGLONG until_ms = 0;
    const int r3 = (*digital1 & CELL_PAD_CTRL_R3) != 0;
    const int n = pad_aim_center_frames();
    if (!n) return;
    if (r3 && !prev) { until_f = g_rfom_play_frames + (unsigned long)n; until_ms = GetTickCount64() + 250; }
    prev = r3;
    if (until_ms && (long)(until_f - g_rfom_play_frames) > 0 && GetTickCount64() < until_ms) { *rx = 128; *ry = 128; }
    else until_ms = 0;
}
static u16 pad_aim_hold(int src, u16 btns, int reset)
{
    static int old = -1;
    pad_feat_init();
    if (!s_pad_aim_hold) return btns;
    if (old < 0) { const char* e = getenv("PAD_AIM_HOLD_OLD"); old = (e && *e && *e != '0') ? 1 : 0;
                   printf("[controls] zoom hold: %s\n", old ? "old one-shot click (PAD_AIM_HOLD_OLD)" : "frame-timed, checked"); }
    /* PAD_AIM_TEST="<press ms>:<release ms>,..." (diagnostics): once logs\aimtest.now exists, the keyboard's
     * zoom button follows that schedule, and every game frame is logged ([aimtest]) until it ends. */
    static int tst = -1, tn = 0; static unsigned tsch[64][2]; static ULONGLONG tt0 = 0, tchk = 0; static unsigned long tlf = ~0ul;
    if (tst < 0) { const char* e = getenv("PAD_AIM_TEST"); tst = 0;
                   for (const char* p = e; p && *p && tn < 64; ) { char* q; unsigned a = (unsigned)strtoul(p, &q, 10); if (*q != ':') break;
                       unsigned b = (unsigned)strtoul(q + 1, &q, 10); tsch[tn][0] = a; tsch[tn][1] = b; tn++; p = *q == ',' ? q + 1 : q; }
                   if (tn) { tst = 1; fprintf(stderr, "[aimtest] %d press/release step(s); waiting for logs\\aimtest.now\n", tn); }
                   if ((e = getenv("PAD_AIM_TEST_RX")) && *e) g_aimtest_rx = atoi(e);
                   if ((e = getenv("PAD_AIM_TEST_MX")) && *e) g_aimtest_mx = atoi(e);
                   if ((e = getenv("PAD_AIM_TEST_BTN")) && !_stricmp(e, "start")) g_aimtest_btn = CELL_PAD_CTRL_START;
                   if (e && !_stricmp(e, "select")) g_aimtest_btn = CELL_PAD_CTRL_SELECT; }
    int tlog = 0;
    if (tst == 1 && src == 0) { const ULONGLONG n = GetTickCount64();
        if (n - tchk >= 250) { tchk = n; const char* da = getenv("PAD_AIM_TEST_AFTER"); if ((da && *da && g_rfom_play_frames >= (unsigned long)atoi(da)) || GetFileAttributesA("logs\\aimtest.now") != INVALID_FILE_ATTRIBUTES) { tst = 2; tt0 = n; g_aimtest_on = 1; fprintf(stderr, "[aimtest] start (rx %d, mouse %d)\n", g_aimtest_rx, g_aimtest_mx); } } }
    if (tst == 2 && src == 0) {
        ULONGLONG el = GetTickCount64() - tt0; int i = 0, dn = 0;
        for (; i < tn; i++) { const ULONGLONG per = tsch[i][0] + tsch[i][1]; if (el < per) { dn = el < tsch[i][0]; break; } el -= per; }
        if (i >= tn) { tst = 3; g_aimtest_on = 0; fprintf(stderr, "[aimtest] done\n"); }
        else { btns = (u16)(dn ? (btns | g_aimtest_btn) : (btns & ~g_aimtest_btn));
               if (g_aimtest_btn != CELL_PAD_CTRL_R3 && dn) { static int pn = -1; if (pn != i) { pn = i; fprintf(stderr, "[aimtest] t=%llu tick=%llu press %d%c", GetTickCount64() - tt0, GetTickCount64(), i, 10); } } if (g_rfom_play_frames != tlf) { tlf = g_rfom_play_frames; tlog = 1; } }
        reset = 0;
    }
    if (!old) {
        static PcxAimHold st[2];
        static int said = 0;
        const int was = st[src].tries;
        const int tin = (btns & CELL_PAD_CTRL_R3) != 0;
        if (src == 1 && g_rfom_input_kbm) reset = 1;   /* the keyboard drives port 0: its own state clicks */
        if (!reset && rfom_zoom_hold_blocked()) reset = 1;
        if (pcx_aim_hold(&st[src], (btns & CELL_PAD_CTRL_R3) != 0, rfom_is_zoomed(), g_rfom_view_fov,
                         GetTickCount64(), g_rfom_play_frames, reset)) btns |= CELL_PAD_CTRL_R3;
        else btns &= (u16)~CELL_PAD_CTRL_R3;
        if (tlog) fprintf(stderr, "[aimtest] t=%llu f=%lu in=%d out=%d zoomed=%d fov=%.2f reset=%d tries=%d\n",
                         GetTickCount64() - tt0, g_rfom_play_frames, tin, (btns & CELL_PAD_CTRL_R3) != 0, rfom_is_zoomed(),
                         (double)g_rfom_view_fov, reset, st[src].tries);
        if (st[src].tries != was && st[src].tries > 1 && said < 40) {
            said++;
            printf("[controls] zoom hold: still zoomed (FOV %.1f), R3 clicked again (%d)\n", (double)g_rfom_view_fov, st[src].tries);
        }
        return btns;
    }
    static int prev[2];
    static ULONGLONG rel[2], pulse[2];
    pad_feat_init();
    if (!s_pad_aim_hold) return btns;
    const ULONGLONG now = GetTickCount64();
    const int down = (btns & CELL_PAD_CTRL_R3) != 0;
    if (reset) { prev[src] = down; rel[src] = pulse[src] = 0; return btns; }
    if (!down && prev[src]) rel[src] = now;
    if (down) rel[src] = 0;
    prev[src] = down;
    if (rel[src] && now - rel[src] >= 40) {
        if (now - rel[src] > 500) rel[src] = 0;
        else if (rfom_is_zoomed()) { pulse[src] = now; rel[src] = 0; }
    }
    if (pulse[src]) {
        if (now - pulse[src] < 60) btns |= CELL_PAD_CTRL_R3;
        else pulse[src] = 0;
    }
    return btns;
}
/* PAD_CROUCH_MODE: "toggle" latches the button (press = on, press again = off) for a game that
 * wants it held; "hold" sends one tap when it goes down and one when it comes up, for a game that
 * toggles on a tap -- so holding crouches and letting go stops. Keyboard (src 0)
 * and controller (src 1); menus (reset) pass the button through and drop any latch. */
static u16 pad_hold_toggle(int src, u16 btns, int reset)
{
    static PcxBtnConv conv[2];
    pad_feat_init();
    if (!s_pad_crouch_mode) return btns;
    const int on = pcx_btn_conv(&conv[src], s_pad_crouch_mode, (btns & PAD_CROUCH_BTN) != 0, GetTickCount64(), reset);
    return (u16)(on ? (btns | PAD_CROUCH_BTN) : (btns & ~PAD_CROUCH_BTN));
}
/* PAD_BACKGROUND_INPUT: may the controllers drive the game while another window has the focus? */
static int pad_bg_input_ok(void)
{
    pad_feat_init();
    return pcx_pad_input_allowed(s_pad_bg_mode, pad_host_window_focused(), s_pad_bg_run);
}
volatile int g_ml_fed_rx = 0, g_ml_fed_ry = 0;   /* last stick deflection fed (-127..127) */
volatile long g_kbm_ml_dx = 0, g_kbm_ml_dy = 0;  /* mouse counts for the direct look */
/* v151: when the keyboard+mouse pad last fed port 0 (a connected controller
 * takes the port and this stops), and whether the look keys (RS_*) drove the
 * stick instead of the mouse: the look code only cancels the stick's turning
 * when the stick IS the mouse, so a controller and the look keys turn as on PS3. */
volatile ULONGLONG g_ml_kbm_ms = 0;
volatile int g_ml_rs_keys = 0;
static double s_ml_deg = 0.05;
static int s_menu_mouse = 1; static long s_menu_step = 150;   /* v160 */

/* v153: melee and interact on separate inputs. On PS3 one button (Triangle)
 * does both: it uses a switch/door/vehicle when one is in reach and melees
 * otherwise. Keys bound to TRIANGLE now only melee; keys bound to INTERACT
 * only use things: project/stubs.cpp (rfom_use_begin) hands the game's
 * "use" checks (func_00296EBC, func_00295FC8) the INTERACT key instead of
 * Triangle. With a controller, pad_interact = <button> does the same for that
 * button (NONE = as on PS3). */
volatile unsigned long long g_kbm_mouse_abs = 0;     /* total mouse travel, counts */
static int s_fe_level = 0;   /* v185: front end is showing a level (online match), see the menu-mode block */
volatile int g_rfom_fe_level = 0;   /* v185: the same, for rsx_d3d12_backend.c (whole-frame presents) */
volatile unsigned long long g_rfom_play_ms = 0;   /* v162: last tick the in-play look code ran (stubs.cpp) */
volatile unsigned long long g_rfom_drive_ms = 0;  /* issue #14: last tick a vehicle's driver input code ran for the keyboard player (stubs.cpp rfom_drive_note) */
volatile unsigned long long g_rfom_dualpistol_ms = 0;  /* last tick the keyboard player was seen holding the Reapers (stubs.cpp dualpistol_watch) */
volatile int g_rfom_pause_ui = 0;   /* v162c: the pause menu loaded its text (stubs.cpp); cleared when play resumes */
volatile unsigned long long g_rfom_menu_press_ms = 0;   /* #2: Start / Select pressed during play (rsx_d3d12_backend.c) */
volatile double g_rfom_view_fov = 82.0;   /* v190e: the player's view FOV (stubs.cpp rfom_fov_note) */
volatile int g_rfom_space_start = 0;   /* v160v: set by stubs.cpp while a level intro card waits for Start */
volatile int g_rfom_use_kbm = 0;              /* an INTERACT key is held */
volatile int g_rfom_kbm_interact_bound = 0;   /* controls.txt binds INTERACT */
volatile int g_rfom_input_kbm = 0;            /* port 0 is the keyboard (no controller) */
volatile u16 g_rfom_pad_btns0 = 0;
volatile u32 g_rfom_pad0_btns = 0;   /* port 0 buttons as the game last read them (incl. keyboard), host bit order */
volatile int g_rfom_input_block = 0;           /* v200: the quit prompt is up -- the game sees no input */            /* controller port 0 buttons (CELL_PAD_CTRL_*) */
volatile u16 g_rfom_pad_interact = 0;         /* controller interact button, 0 = as on PS3 */
/* Last-used input device, for the on-screen button prompts (project/stubs.cpp
 * rfom_text_patch, the menu icon atlas in rsx_d3d12_backend.c):
 * 0 = keyboard+mouse, 1 = Xbox/XInput pad, 2 = PlayStation pad (a Sony HID
 * device is attached). g_rfom_prompt_gen bumps on every change.
 * RFOM_PAD_GLYPHS = auto (default) | xbox | ps picks the pad style. */
volatile int g_rfom_prompt_dev = 0;
volatile long g_rfom_prompt_gen = 0;
/* set by project/stubs.cpp: re-applies the prompts on the game's thread */
void (*volatile g_rfom_prompt_tick)(void) = NULL;
static void ctl_extra_load(void)
{
    /* One-time migration of an older controls.txt: what was "Action / melee"
     * (TRIANGLE) becomes interact, and V becomes melee if it is free. */
    FILE* f = fopen("controls.txt", "r");
    if (!f) return;
    static char lines[200][256]; int n = 0, has_inter = 0, has_tri = 0, v_used = 0;
    while (n < 200 && fgets(lines[n], sizeof lines[n], f)) {
        char tmp[256]; memcpy(tmp, lines[n], sizeof tmp);
        char* h = strchr(tmp, '#'); if (h) *h = 0;
        char* eq = strchr(tmp, '=');
        if (eq) { *eq = 0; char k[64], v[64];
            if (sscanf(tmp, " %63s", k) == 1 && sscanf(eq + 1, " %63s", v) == 1) {
                if (!_stricmp(v, "INTERACT")) has_inter = 1;
                if (!_stricmp(v, "TRIANGLE")) has_tri = 1;
                if (!_stricmp(k, "V")) v_used = 1;
                if (!_stricmp(k, "pad_interact")) {
                    u16 b = 0; g_rfom_pad_interact = (kbm_action(v, &b) == KA_BTN) ? b : 0; }
            } }
        n++;
    }
    fclose(f);
    if (has_inter || !has_tri) { g_rfom_kbm_interact_bound = has_inter; return; }
    FILE* w = fopen("controls.txt", "w");
    if (!w) return;
    for (int i = 0; i < n; i++) {
        char* L = lines[i];
        char* eq = strchr(L, '='); char* h = strchr(L, '#');
        if (eq && (!h || h > eq)) {
            char k[64], v[64];
            if (sscanf(L, " %63[^= \t]", k) == 1 && sscanf(eq + 1, " %63s", v) == 1 && !_stricmp(v, "TRIANGLE")) {
                fprintf(w, "%-10s = %-10s # Interact / use\n", k, "INTERACT");
                continue;
            }
        }
        fputs(L, w);
        if (!strchr(L, '\n')) fputc('\n', w);
    }
    if (!v_used) fprintf(w, "%-10s = %-10s # Melee\n", "V", "TRIANGLE");
    fclose(w);
    g_rfom_kbm_interact_bound = 1;
    printf("[controls] controls.txt updated: melee and interact are separate now (V = melee)\n");
}
static void kbm_load(void)
{
    FILE* f = fopen("controls.txt", "r");
    if (!f) {
        FILE* w = fopen("controls.txt", "w");
        if (w) { fputs(s_kbm_default, w); fclose(w); }
        f = fopen("controls.txt", "r");
    }
    char line[256];
    s_kbm_n = 0;
    while (f && fgets(line, sizeof line, f)) {
        char* h = strchr(line, '#'); if (h) *h = 0;
        char* eq = strchr(line, '='); if (!eq) continue;
        *eq = 0;
        char k[64], v[64];
        if (sscanf(line, " %63s", k) != 1 || sscanf(eq + 1, " %63s", v) != 1) continue;
        if (!_stricmp(k, "mouse_sensitivity")) { s_kbm_sens = atof(v); continue; }
        if (!_stricmp(k, "mouse_invert_y"))    { s_kbm_invert = atoi(v); continue; }
        if (!_stricmp(k, "mouse_deadzone"))    { s_kbm_dz = atof(v); continue; }
        if (!_stricmp(k, "mouse_smoothing"))   { s_kbm_smooth = atof(v); continue; }
        if (!_stricmp(k, "mouse_release_key")) { int vk = kbm_key(v); if (vk) s_kbm_toggle_vk = vk; continue; }
        if (!_stricmp(k, "mouse_look"))        { g_ml_mode = _stricmp(v, "stick") ? 1 : 0; continue; }
        if (!_stricmp(k, "mouse_degrees_per_count")) { s_ml_deg = atof(v); continue; }
        if (!_stricmp(k, "mouse_tank_sensitivity")) continue;   /* stubs.cpp tank_sens_load */
        if (!_stricmp(k, "pad_interact")) continue;               /* ctl_extra_load */
        if (!_stricmp(k, "menu_mouse"))       { s_menu_mouse = atoi(v); continue; }
        if (!_stricmp(k, "menu_mouse_step"))  { s_menu_step = atol(v); continue; }
        int vk = kbm_key(k); u16 btn = 0; int act = kbm_action(v, &btn);
        if (!vk || !act) { printf("[controls] ignored line: %s = %s\n", k, v); continue; }
        if (act == KA_INTERACT) g_rfom_kbm_interact_bound = 1;
        if (s_kbm_n < (int)(sizeof s_kbm / sizeof s_kbm[0])) { s_kbm[s_kbm_n].vk = vk; s_kbm[s_kbm_n].act = act; s_kbm[s_kbm_n].btn = btn; s_kbm_n++; }
    }
    if (f) fclose(f);
    { const char* e = getenv("RFOM_WEAPON_KEYS");
      if (e && atoi(e) > 0) {
          int out = 0, dropped = 0;
          for (int i = 0; i < s_kbm_n; i++) {
              if (s_kbm[i].vk >= '1' && s_kbm[i].vk <= '9' && s_kbm[i].act != KA_WEAPON) { dropped++; continue; }
              s_kbm[out++] = s_kbm[i];
          }
          s_kbm_n = out;
          for (int d = 1; d <= 9 && s_kbm_n < (int)(sizeof s_kbm / sizeof s_kbm[0]); d++) {
              int dup = 0;
              for (int i = 0; i < s_kbm_n; i++) if (s_kbm[i].vk == '0' + d) dup = 1;
              if (!dup) { s_kbm[s_kbm_n].vk = '0' + d; s_kbm[s_kbm_n].act = KA_WEAPON; s_kbm[s_kbm_n].btn = (u16)d; s_kbm_n++; }
          }
          printf("[controls] number keys 1-9 pick weapons (RFOM_WEAPON_KEYS); %d other binding(s) on 1-9 replaced\n", dropped);
      } }
    g_ml_deg_per_count = s_ml_deg * s_kbm_sens;
    g_ml_invert_y = s_kbm_invert;
    printf("[controls] %d bindings loaded from controls.txt (sens %.2f, deadzone %.2f, mouse look %s, %.3f deg/count)\n",
           s_kbm_n, s_kbm_sens, s_kbm_dz, g_ml_mode ? "direct" : "stick", g_ml_deg_per_count);
}

static u8 kbm_mouse_axis(double v, kbm_stick_carry* carry)
{
    /* v: deflection fraction, signed. Past the deadzone, linear to full, with the
     * fraction of a stick step carried to the next poll (kbm_stick.h): vehicle and
     * turret aiming with the mouse turns smoothly instead of in steps. */
    return (u8)kbm_stick_axis(v, s_kbm_dz, carry);
}

/* v152: the game's controller screen lets the player swap which button does
 * what. It keeps the layout as 16 action -> button masks at the start of its
 * options block (found by project/stubs.cpp; game word = digital2 | digital1<<8).
 * Keys are bound to ACTIONS in the launcher, so a key's button is translated
 * through the default -> current table: a swap made on the controller screen
 * changes the controller, never what a key does. */
volatile u32 g_rfom_opts_ea = 0;
static const u16 s_def_layout[16] = { 0x0004, 0x0080, 0x0040, 0x0800, 0x1000, 0x4000, 0x0020, 0x0010,
                                      0x8000, 0x0008, 0x0001, 0x1000, 0x2000, 0x4000, 0x0002, 0x0400 };   /* as shipped (v152 log) */
static u32 kbm_unswap(u32 hsb)
{
    extern uint8_t* vm_base;
    const u32 o = g_rfom_opts_ea;
    { static int said = 0;   /* v190e: say once when the layout table was never found */
      if (!o && hsb && !said) { said = 1; printf("[controls] game button layout: options block not found yet (no swap applied)\n"); } }
    if (!o || !vm_base || !hsb) return hsb;
    u16 cur[16];
    for (int i = 0; i < 16; i++) { const uint8_t* p = vm_base + o + 4 * i; cur[i] = (u16)((p[2] << 8) | p[3]); }
    /* v190c: log the game's button layout whenever it changes (which slots
     * the controller screen moved away from the shipped layout). */
    { static u16 last[16]; static int have = 0;
      if (!have || memcmp(last, cur, sizeof cur)) {
          have = 1; memcpy(last, cur, sizeof cur);
          char b[512]; int n = snprintf(b, sizeof b, "[controls] game button layout:");
          int moved = 0;
          for (int i = 0; i < 16; i++) if (cur[i] != s_def_layout[i]) { moved++; n += snprintf(b + n, sizeof b - n, " slot%d 0x%04X->0x%04X", i, s_def_layout[i], cur[i]); }
          if (!moved) snprintf(b + n, sizeof b - n, " as shipped");
          printf("%s\n", b);
      } }
    /* game word: digital1 in the high byte, digital2 in the low byte with its
     * nibbles swapped (L2/R2/L1/R1 = 0x10/0x20/0x40/0x80, Tri/Circle/Cross/Square
     * = 0x01..0x08) -- a crouch (L2) <-> d-pad up swap moved 0x10 <-> 0x1000. */
#define NSW(x) ((u16)((((x) >> 4) & 0x0F) | (((x) & 0x0F) << 4)))
    const u16 g = (u16)(((hsb & 0xFF) << 8) | NSW((hsb >> 8) & 0xFF));
    u16 out = 0;
    for (int b = 0; b < 16; b++) {
        const u16 bit = (u16)(1u << b);
        if (!(g & bit)) continue;
        /* the slots the player moved define the swap (some buttons appear in
         * two slots, e.g. d-pad up for two actions; an unmoved twin must not hide it) */
        u16 to = bit;
        for (int i = 0; i < 16; i++)
            if (s_def_layout[i] == bit && cur[i] != bit && cur[i] && !(cur[i] & (cur[i] - 1))) { to = cur[i]; break; }
        out |= to;
    }
    return (u32)(((out >> 8) & 0xFF) | ((u32)NSW(out & 0xFF) << 8));
#undef NSW
}
/* PC port extras: reload controls.txt after an in-game rebind; see/rewrite each XInput pad state (remap, southpaw) */
static volatile int s_kbm_reload = 0;
void cellpad_reload_controls(void) { s_kbm_reload = 1; }
void (*volatile g_port_xi_hook)(int port, void* gamepad) = 0;
/* PORT_KBM_WHEEL: set while the weapon wheel takes the mouse; the direct mouse
 * look (project/stubs.cpp) drops its counts then, so the view holds still. */
volatile int g_kbm_wheel_look_off = 0;
static kbm_wheel s_kbm_wheel;   /* PORT_KBM_WHEEL state (kbm_stick.h) */
static int s_menu_last = 0;     /* menu mode at the last keyboard poll */
/* The weapon wheel's button: Resistance: Fall of Man opens it by holding R2 ("Weapon wheel"). */
#define KBM_WHEEL_BTN CELL_PAD_CTRL_R2
/* PORT_KBM_WHEEL: 0 = off (old behaviour); 1 (default) = the wheel direction goes
 * to the left stick and, with direct mouse look, to the right stick too (the look
 * code ignores its stick then; which one the wheel reads was not checked in this
 * game); left = the left stick only. */
static int kbm_wheel_mode(void)
{
    static int m = -1;
    if (m < 0) {
        const char* e = getenv("PORT_KBM_WHEEL");
        m = !e || !*e ? 1 : !_stricmp(e, "left") ? 2 : atoi(e) ? 1 : 0;
        printf("[controls] weapon wheel on keyboard & mouse: %s (PORT_KBM_WHEEL)\n",
               m == 0 ? "off" : m == 2 ? "mouse / keys select, left stick only" : "mouse / keys select");
    }
    return m;
}

static void pad_poll_keyboard(void)
{
    static int off = -1;
    if (off < 0) off = getenv("PAD_NO_KEYBOARD") ? 1 : 0;
    if (off) return;
    static int loaded = 0;
    if (s_kbm_reload) { s_kbm_reload = 0; loaded = 0; }
    if (!loaded) { loaded = 1; kbm_load(); }

    PadHostState* hs = &s_host_state[0];
    static int aimtest_bg = -1;   /* PAD_AIM_TEST runs (diagnostics) in a background window too */
    if (aimtest_bg < 0) aimtest_bg = getenv("PAD_AIM_TEST") ? 1 : 0;
    if (!pad_host_window_focused() && !aimtest_bg) {
        /* Release everything on focus loss, or a key held while alt-tabbing
         * would stay down forever; and give the mouse back. */
        hs->buttons = 0;
        g_rfom_use_kbm = 0;
        hs->analog_lx = hs->analog_ly = 128;
        hs->analog_rx = hs->analog_ry = 128;
        hs->trigger_l2 = hs->trigger_r2 = 0;
        hs->connected = 1;
        g_kbm_wheel_look_off = 0;
#ifndef R1_CE_BINDINGS
        ClipCursor(NULL);
#endif
        InterlockedExchange(&g_kbm_mouse_dx, 0); InterlockedExchange(&g_kbm_mouse_dy, 0);
        InterlockedExchange(&g_kbm_wheel, 0);
        return;
    }

    /* Mouse capture toggle (edge-triggered). */
    { static int was = 0; int down = (GetAsyncKeyState(s_kbm_toggle_vk) & 0x8000) != 0;
      if (down && !was) { g_kbm_capture = !g_kbm_capture;
          printf("[controls] mouse %s\n", g_kbm_capture ? "captured" : "released"); }
      was = down; }
#ifdef R1_CE_BINDINGS
    CeMouseFrame mouse = ce_mouse_poll(1, g_kbm_capture);
    /* The window thread may not have granted the capture request yet. */
    const int mouse_captured = mouse.held;
    if (mouse.held) {
        InterlockedExchangeAdd(&g_kbm_mouse_dx, mouse.dx);
        InterlockedExchangeAdd(&g_kbm_mouse_dy, mouse.dy);
        InterlockedExchangeAdd(&g_kbm_wheel, mouse.wheel);
        if (mouse.dx || mouse.dy) {
            InterlockedExchangeAdd(&g_kbm_ml_dx, mouse.dx);
            InterlockedExchangeAdd(&g_kbm_ml_dy, mouse.dy);
            cellMouse_moveEvent(0, (s8)max(-128, min(127, mouse.dx)), (s8)max(-128, min(127, mouse.dy)));
        }
        if (mouse.wheel) cellMouse_wheelEvent(0, (s8)max(-128, min(127, mouse.wheel)));
    } else {
        InterlockedExchange(&g_kbm_ml_dx, 0);
        InterlockedExchange(&g_kbm_ml_dy, 0);
    }
#else
    const int mouse_captured = g_kbm_capture;
    if (g_kbm_capture && g_kbm_hwnd) {
        RECT rc; POINT c;
        if (GetClientRect((HWND)g_kbm_hwnd, &rc)) {
            c.x = (rc.left + rc.right) / 2; c.y = (rc.top + rc.bottom) / 2;
            ClientToScreen((HWND)g_kbm_hwnd, &c);
            RECT one = { c.x, c.y, c.x + 1, c.y + 1 };
            ClipCursor(&one);
        }
    } else ClipCursor(NULL);
#endif

    /* Wheel: each notch is a short press. */
    static int wheel_up_frames = 0, wheel_dn_frames = 0;
    static ULONGLONG s_scope_up_until = 0, s_scope_dn_until = 0;   /* v190f */
    { long w = InterlockedExchange(&g_kbm_wheel, 0);
      if (w > 0) wheel_up_frames = 4; else if (w < 0) wheel_dn_frames = 4;
      /* v190f: in a sniper scope the game's zoom starts slow and speeds up the
       * longer its button is HELD, so separate wheel taps only inched it. In
       * the scope each notch holds the zoom button for RFOM_SCOPE_HOLD_MS
       * (default 130) more, up to 400 ms ahead: steady scrolling = one long
       * hold that accelerates like a held d-pad. 0 = taps as before. */
      static int hold = -1;
      if (hold < 0) { const char* e = getenv("RFOM_SCOPE_HOLD_MS"); hold = e ? atoi(e) : 130; }
      if (w && hold > 0 && g_rfom_view_fov > 1.0 && g_rfom_view_fov < 45.0) {
          const ULONGLONG tn = GetTickCount64();
          ULONGLONG* u = w > 0 ? &s_scope_up_until : &s_scope_dn_until;
          if (w > 0) s_scope_dn_until = 0; else s_scope_up_until = 0;   /* reversing stops the other way */
          ULONGLONG b = *u > tn ? *u : tn;
          { long nn = (w > 0 ? w : -w) / 120; if (nn < 1) nn = 1;   /* raw wheel delta: 120 a notch */
            b += (ULONGLONG)hold * (ULONGLONG)nn; }
          if (b > tn + 400) b = tn + 400;
          *u = b;
      } }
    { const ULONGLONG tn = GetTickCount64();
      if (!(g_rfom_view_fov > 1.0 && g_rfom_view_fov < 45.0)) s_scope_up_until = s_scope_dn_until = 0;   /* left the scope */
      if (tn < s_scope_up_until && wheel_up_frames < 1) wheel_up_frames = 1;
      if (tn < s_scope_dn_until && wheel_dn_frames < 1) wheel_dn_frames = 1; }

    u16 btns = 0; int lx = 0, ly = 0, krx = 0, kry = 0, interact = 0;
    u16 wup_btn = 0;   /* v190e: buttons the wheel-up notch pressed this poll */
    int wheel_key = 0; /* PORT_KBM_WHEEL: a key bound to the weapon wheel button is held (not a mouse-wheel notch) */
    /* RFOM_KBM_DUAL_PISTOL_RMB (default 1): while the keyboard player holds the
     * Reapers (two pistols: R1 fires the right one, L1 = alternate fire the left
     * one), the right mouse button presses what the middle button is bound to
     * (MOUSE3 = L1 by default) instead of its own binding (MOUSE2 = R3 zoom), so
     * left / right click fire the right / left gun. The middle button keeps
     * working. No middle-button binding = no change. Other weapons and vehicles
     * keep the right button's binding. */
    u16 dual_mmb_btns;
    unsigned weapon_down = 0;
    { static int en = -1;
      if (en < 0) { const char* e = getenv("RFOM_KBM_DUAL_PISTOL_RMB"); en = (e && atoi(e) == 0) ? 0 : 1; }
      dual_mmb_btns = kbm_reaper_buttons(s_kbm, s_kbm_n, en, mouse_captured,
                                          GetTickCount64(), g_rfom_dualpistol_ms, g_rfom_drive_ms);
      if (dual_mmb_btns) {
          static int said = 0;
          if (!said) { said = 1; printf("[controls] Reapers: right mouse = left gun (RFOM_KBM_DUAL_PISTOL_RMB)\n"); }
      } }
    for (int i = 0; i < s_kbm_n; i++) {
        int vk = s_kbm[i].vk, down;
        if (dual_mmb_btns && vk == VK_RBUTTON) continue;   /* its own binding is replaced below */
        if (vk == KBM_WHEEL_UP) down = wheel_up_frames > 0;
        else if (vk == KBM_WHEEL_DOWN) down = wheel_dn_frames > 0;
        else if (!kbm_button_allowed(vk, mouse_captured)) down = 0;
        else down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (!down) continue;
        switch (s_kbm[i].act) {
        case KA_BTN: btns |= s_kbm[i].btn; if (vk == KBM_WHEEL_UP) wup_btn |= s_kbm[i].btn;
                     if ((s_kbm[i].btn & KBM_WHEEL_BTN) && vk != KBM_WHEEL_UP && vk != KBM_WHEEL_DOWN) wheel_key = 1; break;
        case KA_LS_UP: ly -= 1; break;    case KA_LS_DOWN: ly += 1; break;
        case KA_LS_LEFT: lx -= 1; break;  case KA_LS_RIGHT: lx += 1; break;
        case KA_RS_UP: kry -= 1; break;   case KA_RS_DOWN: kry += 1; break;
        case KA_RS_LEFT: krx -= 1; break; case KA_RS_RIGHT: krx += 1; break;
        case KA_INTERACT: interact = 1; break;
        case KA_WEAPON: weapon_down |= 1u << s_kbm[i].btn; break;
        }
    }
    { static unsigned prev = 0; const unsigned pressed = weapon_down & ~prev; prev = weapon_down;
      for (int d = 1; d <= 10; d++) if (pressed & (1u << d)) { InterlockedExchange(&g_rfom_weapon_req, d); break; } }
    if (dual_mmb_btns && (GetAsyncKeyState(VK_RBUTTON) & 0x8000)) btns |= dual_mmb_btns;
    if (wheel_up_frames > 0) wheel_up_frames--;
    if (wheel_dn_frames > 0) wheel_dn_frames--;
    /* the weapon wheel button went down in a menu (menu mode before the press) */
    const int wheel_menu = s_kbm_wheel.down ? s_kbm_wheel.menu : s_menu_last;
    static int fe2_game = -1;   /* not the front-end executable */
    if (fe2_game < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
                        const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
                        fe2_game = _stricmp(b, "ResistanceFoM.exe") ? 1 : 0; }
    /* v190e: sniper scope (the game's view FOV under 45 degrees: the Fareye is
     * ~27, ADS zooms ~65). In the scope the game zooms in with L2 -- the crouch
     * button -- so Shift zoomed in and also stood the player up, while the wheel
     * only zoomed out (d-pad down). Scoped: the crouch keys don't press L2, and a
     * wheel-up notch presses L2 (zoom in) in place of its normal button.
     * RFOM_SCOPE_WHEEL=0 = old behaviour. */
    { static int en = -1;
      if (en < 0) { const char* e = getenv("RFOM_SCOPE_WHEEL"); en = e ? atoi(e) : 0; }   /* v190g: off -- the user's save had crouch <-> d-pad up swapped; with the shipped layout the scope zooms on d-pad up/down and this made wheel-up crouch */
      static int fe = -1;
      if (fe < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
                    const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
                    fe = _stricmp(b, "ResistanceFoM.exe") ? 0 : 1; }
      if (en && !fe) {
          const double fov = g_rfom_view_fov;
          if (fov > 1.0 && fov < 45.0) {
              btns &= (u16)~CELL_PAD_CTRL_L2;
              if (wup_btn) btns = (u16)((btns & ~wup_btn) | CELL_PAD_CTRL_L2);
          }
      } }

    /* Mouse -> right stick: counts/second, smoothed, scaled so that
     * ~2500 counts/s (a brisk flick at 800 dpi) is full deflection. */
    static ULONGLONG last = 0; static double vx = 0, vy = 0;
    ULONGLONG now = GetTickCount64();
    /* the poll interval from the performance counter: the 15.6 ms system tick made it jump
     * between 0 (read as 1 ms: a 16x speed spike), 16 and 31 ms -- turret jitter */
    static LARGE_INTEGER qf, ql;
    LARGE_INTEGER qn; QueryPerformanceCounter(&qn);
    if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
    double dt = (last && ql.QuadPart && qf.QuadPart > 0) ? (double)(qn.QuadPart - ql.QuadPart) / (double)qf.QuadPart : 0.016;
    if (dt < 0.0002) dt = 0.0002; if (dt > 0.1) dt = 0.1;
    last = now; ql = qn;
    long mdx = InterlockedExchange(&g_kbm_mouse_dx, 0), mdy = InterlockedExchange(&g_kbm_mouse_dy, 0);
    if (!g_kbm_capture) mdx = mdy = 0;
    if (g_aimtest_on && g_aimtest_mx) { mdx += g_aimtest_mx; InterlockedExchangeAdd(&g_kbm_ml_dx, g_aimtest_mx); }   /* PAD_AIM_TEST_MX */
    g_kbm_mouse_abs += (unsigned long long)(labs(mdx) + labs(mdy));   /* v159: grab escape meter */
    /* v160: menus (front end, ResistanceFoM.exe) on keyboard & mouse. The
     * front end only knows the d-pad and Cross/Circle, so: moving the mouse
     * steps the highlight (one d-pad press per menu_mouse_step counts), the
     * wheel and arrow keys/WASD step too, left click / Enter / Space = select
     * (Cross; Enter also Start), right click / Esc / Backspace = back (Circle).
     * The in-game bindings are not used here. menu_mouse = 0 in controls.txt
     * turns it off. */
    { static int fe = -1;
      if (fe < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
                    const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
                    fe = (!_stricmp(b, "ResistanceFoM.exe") && s_menu_mouse) ? 1 : 0;
                    if (fe) printf("[controls] menu mode: WASD / arrows move, Space / Enter select, Esc / Backspace back\n"); }
      /* v185: online matches run INSIDE the front end (no exitspawn to
       * game.self), and menu mode turned WASD into the d-pad and dropped the
       * mouse -- a keyboard player could not move or look. The front end's
       * menus draw ~50-80 guest draws a frame, a level 1000+: above 400 for
       * 1 s = in a level (the controls.txt game bindings apply), below 200 for
       * 1 s = back in the menus. Only with online play on (PS3_NET_ONLINE):
       * offline a level never runs in the front end. RFOM_FE_LEVEL_DRAWS=n sets
       * the threshold, 0 disables. */
      int fe_level = s_fe_level;
      if (fe) {
          extern volatile unsigned g_rsx_frame_draws;
          static int thr = -1; static ULONGLONG hi_since = 0, lo_since = 0;
          if (thr < 0) { const char* e = getenv("RFOM_FE_LEVEL_DRAWS"); thr = e ? atoi(e) : (getenv("PS3_NET_ONLINE") ? 400 : 0); }
          const unsigned d = g_rsx_frame_draws;
          if (thr > 0 && d > (unsigned)thr) { lo_since = 0; if (!hi_since) hi_since = now; }
          else if (d < (unsigned)thr / 2) { hi_since = 0; if (!lo_since) lo_since = now; }
          const int was = fe_level;
          if (!fe_level && hi_since && now - hi_since >= 1000) fe_level = 1;
          if (fe_level && lo_since && now - lo_since >= 1000) fe_level = 0;
          if (fe_level != was) printf("[controls] front end %s (%u draws/frame): %s\n",
                                      fe_level ? "in a level" : "back in the menus", d,
                                      fe_level ? "game controls" : "menu controls");
          s_fe_level = fe_level; g_rfom_fe_level = fe_level;
      }
      if (fe && !fe_level) {
        static long acc_x = 0, acc_y = 0; static int pend_x = 0, pend_y = 0;
        static ULONGLONG ph_t = 0; static int ph = 0; static u16 ph_btn = 0;   /* pulse: 0 idle, 1 down, 2 gap */
        if (s_menu_mouse >= 2) { acc_x += mdx; acc_y += mdy; }   /* v160b: stepping by mouse motion off (menu_mouse = 2 turns it on) */
        const long st = s_menu_step > 10 ? s_menu_step : 150, stx = st * 2;
        while (acc_y >=  st) { acc_y -= st; if (pend_y < 3) pend_y++; }
        while (acc_y <= -st) { acc_y += st; if (pend_y > -3) pend_y--; }
        while (acc_x >=  stx) { acc_x -= stx; if (pend_x < 3) pend_x++; }
        while (acc_x <= -stx) { acc_x += stx; if (pend_x > -3) pend_x--; }
        if (ph == 0 && (pend_y || pend_x)) {
            if (pend_y) { ph_btn = pend_y > 0 ? CELL_PAD_CTRL_DOWN : CELL_PAD_CTRL_UP; pend_y += pend_y > 0 ? -1 : 1; acc_x = 0; }
            else { ph_btn = pend_x > 0 ? CELL_PAD_CTRL_RIGHT : CELL_PAD_CTRL_LEFT; pend_x += pend_x > 0 ? -1 : 1; }
            ph = 1; ph_t = now;
        }
        if (ph == 1 && now - ph_t >= 45) { ph = 2; ph_t = now; }
        if (ph == 2 && now - ph_t >= 45) ph = 0;
        u16 m = 0;
        #define KD(vk) ((GetAsyncKeyState(vk) & 0x8000) != 0)
        if (KD(VK_RETURN)) m |= CELL_PAD_CTRL_CROSS | CELL_PAD_CTRL_START;
        if (KD(VK_SPACE)) m |= CELL_PAD_CTRL_CROSS;
        if (KD(VK_ESCAPE) || KD(VK_BACK)) m |= CELL_PAD_CTRL_CIRCLE;
        if (KD(VK_UP) || KD('W')) m |= CELL_PAD_CTRL_UP;            /* v160i: keyboard only (user) */
        if (KD(VK_DOWN) || KD('S')) m |= CELL_PAD_CTRL_DOWN;
        if (KD(VK_LEFT) || KD('A')) m |= CELL_PAD_CTRL_LEFT;
        if (KD(VK_RIGHT) || KD('D')) m |= CELL_PAD_CTRL_RIGHT;
        #undef KD
        if (ph == 1) m |= ph_btn;
        /* v185: the front end's prompts name the controls.txt key of each pad
         * button ("[Shift] VOTE TO START" / "[Shift] CREATE GAME" = L2, "TEXT
         * CHAT" = R2, "SCROLL" = L1/L2, Square/Triangle options, Select = buddy
         * list), but only the d-pad and Cross/Circle/Start got through, so those
         * prompts could never be answered from the keyboard. Keep the bound
         * shoulder/face/Select buttons (mouse buttons only count when captured).
         * Online only: the offline menus get exactly what they got before. */
        { static int online = -1;
          if (online < 0) online = getenv("PS3_NET_ONLINE") ? 1 : 0;
          if (online)
              m |= (u16)(btns & (CELL_PAD_CTRL_L1 | CELL_PAD_CTRL_L2 | CELL_PAD_CTRL_R1 | CELL_PAD_CTRL_R2 |
                                 CELL_PAD_CTRL_SQUARE | CELL_PAD_CTRL_TRIANGLE | CELL_PAD_CTRL_SELECT)); }
        btns = pad_kb_confirm(m); lx = ly = krx = kry = 0; interact = 0;
        mdx = mdy = 0;                       /* the mouse is the highlight here, not a stick */
      } }
    double ix = (double)mdx / dt, iy = (double)mdy / dt;
    double al = s_kbm_smooth > 0 ? 1.0 - exp(-dt / s_kbm_smooth) : 1.0;
    vx += (ix - vx) * al; vy += (iy - vy) * al;
    double fx = vx * s_kbm_sens / 2500.0, fy = vy * s_kbm_sens / 2500.0;
    if (s_kbm_invert) fy = -fy;
    pad_feat_init();
    fy *= g_ml_sens_y;

    /* v162: in-game menus (pause etc.) only read the d-pad and Cross/Circle, but WASD are
     * bound to the left stick. While the in-play look code isn't running (paused, menus),
     * WASD / arrows also press the d-pad, Enter = Cross, Backspace = Circle. Esc stays Start. */
    int menu_raw = 0;
    int drive_steer = 0;   /* issue #14: A/D steering while driving (kbm_drive.h) */
    int kbm_driving = 0;   /* RFOM_KBM_DRIVE_FIX: in the driver's seat (crouch toggle off) */
    { static int fe2 = -1;
      if (fe2 < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
                     const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
                     fe2 = _stricmp(b, "ResistanceFoM.exe") ? 1 : 0; }
      /* v190c: holding the weapon wheel (R2) also stops the in-play look code,
       * which made this think a menu was open: a held S then pressed d-pad down
       * = "previous grenade" (user: E sometimes switched grenades). While R2 is
       * held, and for 300 ms after, it is gameplay, not a menu. */
      static ULONGLONG s_r2_ms = 0;
      if (btns & CELL_PAD_CTRL_R2) s_r2_ms = now;
      const int menu = fe2 && g_rfom_play_ms && now - g_rfom_play_ms > 200 && (!s_r2_ms || now - s_r2_ms > 300);
      /* PORT_KBM_WHEEL: menu mode without the R2 grace. E/R2 is also the vehicle
       * throttle, so a throttle re-tap inside the 300 ms grace must not arm the wheel. */
      s_menu_last = fe2 && g_rfom_play_ms && now - g_rfom_play_ms > 200;
      { static int was = -1;
        if (menu != was) { was = menu; static int n = 0;
          static int dg = -1; if (dg < 0) { const char* e = getenv("PORT_STATS_LOG"); dg = (e && atoi(e)) ? 1 : 0; }
          if (dg && n++ < 200) { FILE* f = fopen("logs\\menumode.txt", n == 1 ? "w" : "a");
                           if (f) { fprintf(f, "t=%llu menu=%d space_start=%d pause_ui=%d\n", now, menu, (int)g_rfom_space_start, (int)g_rfom_pause_ui); fclose(f); } } } }
      static int s_esc_armed = 0;
      if (!menu) s_esc_armed = 0;
      if (menu) {
        #define KD(vk) ((GetAsyncKeyState(vk) & 0x8000) != 0)
        if (KD(VK_UP) || KD('W')) btns |= CELL_PAD_CTRL_UP;
        if (KD(VK_DOWN) || KD('S')) btns |= CELL_PAD_CTRL_DOWN;
        if (KD(VK_LEFT) || KD('A')) btns |= CELL_PAD_CTRL_LEFT;
        if (KD(VK_RIGHT) || KD('D')) btns |= CELL_PAD_CTRL_RIGHT;
        u16 kc = 0;   /* keyboard confirm / back (pad_kb_confirm) */
        if (KD(VK_RETURN)) kc |= CELL_PAD_CTRL_CROSS;
        if (KD(VK_BACK)) kc |= CELL_PAD_CTRL_CIRCLE;
        /* v162c: in the pause menu Esc = back (O), like G; on the top page O also resumes.
         * The Esc press that opened the pause must be let go first. */
        if (!KD(VK_ESCAPE)) s_esc_armed = 1;
        if (g_rfom_pause_ui) {
            btns &= (u16)~CELL_PAD_CTRL_START;
            if (s_esc_armed && KD(VK_ESCAPE)) kc |= CELL_PAD_CTRL_CIRCLE;
        }
        btns |= pad_kb_confirm(kc);
        #undef KD
        lx = ly = 0;   /* the stick would fight the d-pad on some screens */
        menu_raw = 1;  /* v162b: menus read raw buttons -- the controller-screen swap (e.g. crouch <-> d-pad up) must not apply */
      }
      /* Issue #14: W/S drive and A/D steer, but only while driving
       * (kbm_drive_active: the Lynx driver input code ran in the last 200 ms).
       * Added after s_r2_ms / menu were decided, so it never extends menu mode.
       * RFOM_KBM_DRIVE=0: W/S/A/D only press the d-pad here, as before.
       * RFOM_KBM_DRIVE_FIX (default 1; 0 = the 0.3.x mapping below):
       *  - W / S press the Lynx's own gas / brake-reverse buttons, Cross and L2
       *    (the Jump and Crouch keys: players drive with Space and reverse with
       *    C). The old mapping pressed R2 / L2, but R2 is not gas -- W did nothing.
       *  - it does not depend on the look code being off (the driver seat test
       *    alone decides), so W/S/A/D also drive right after an E press and when
       *    the look code keeps running in the seat; while driving W/S no longer
       *    press d-pad up / down (the game reads those as gas / brake too) and
       *    no longer push the left stick up / down. A/D steering is unchanged
       *    from 0.3.x (left stick X, d-pad left / right in menu mode, plus the
       *    right stick via kbm_drive_rx): the Lynx does not steer from the right
       *    stick alone, so releasing the rest broke steering.
       *  - the crouch key (L2) is never latched by PAD_CROUCH_MODE=toggle there. */
      { static int dv = -1, dfix = -1;
        if (dv < 0) { const char* e = getenv("RFOM_KBM_DRIVE"); dv = (e && atoi(e) == 0) ? 0 : 1; }
        if (dfix < 0) { const char* e = getenv("RFOM_KBM_DRIVE_FIX"); dfix = (e && atoi(e) == 0) ? 0 : 1; }
        #define KD(vk) ((GetAsyncKeyState(vk) & 0x8000) != 0)
        if (dfix) {
          const int act = kbm_drive_active(dv, now, g_rfom_drive_ms, 1, g_rfom_pause_ui, g_rfom_space_start);
          if (kbm_drive_active(1, now, g_rfom_drive_ms, 1, g_rfom_pause_ui, g_rfom_space_start)) kbm_driving = 1;
          if (act) {
            if (menu) {   /* menu mode added W/S as d-pad up / down: keep only the arrow keys' */
              if (!KD(VK_UP)) btns &= (u16)~CELL_PAD_CTRL_UP;
              if (!KD(VK_DOWN)) btns &= (u16)~CELL_PAD_CTRL_DOWN;
            }
            btns |= (u16)kbm_drive_map(act, KD('W'), KD('S'), KD('A'), KD('D'),
                                       CELL_PAD_CTRL_CROSS, CELL_PAD_CTRL_L2, &drive_steer);
            ly = 0;   /* W/S must not push the stick; A/D steering (lx, d-pad left / right) stays as in 0.3.x */
            { static int said = 0;
              if (!said) { said = 1; printf("[controls] Lynx driver seat: W/S = gas / brake-reverse (Cross / L2), A/D steer (RFOM_KBM_DRIVE_FIX)\n"); } }
          }
        } else if (menu) {
          btns |= (u16)kbm_drive_map(kbm_drive_active(dv, now, g_rfom_drive_ms, menu, g_rfom_pause_ui, g_rfom_space_start),
                                     KD('W'), KD('S'), KD('A'), KD('D'),
                                     CELL_PAD_CTRL_R2, CELL_PAD_CTRL_L2, &drive_steer);
        }
        #undef KD
      } }
    /* v191 (experimental, RFOM_MP_PAUSE_KEYS=1; off by default): the pause menu of
     * an online match (front end, s_fe_level). The match keeps running, so the
     * v162 menu test (the look code stopped) never fires and the menu, which only
     * reads the d-pad and Cross/Circle, got WASD as the left stick and arrows as
     * whatever they are bound to. No pause flag of the game is known, so the
     * pause is followed from Start: a Start press (Esc) opens it, the next one
     * closes it. While open: WASD / arrows = d-pad, Enter = Cross (Space keeps
     * its binding, Cross by default), Backspace = Circle; Enter bound to Start
     * selects instead. Mouse motion (looking around: the menu was left another
     * way, e.g. Resume) ends it. */
    { static int en = -1, fe5 = -1;
      if (en < 0) { const char* e = getenv("RFOM_MP_PAUSE_KEYS"); en = (e && atoi(e)) ? 1 : 0; }
      if (fe5 < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
                     const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
                     fe5 = _stricmp(b, "ResistanceFoM.exe") ? 0 : 1; }
      static int paused = 0, was_start = 0, said = 0; static long mv = 0; static ULONGLONG mv_t = 0;
      if (!en || !fe5 || !s_fe_level) { paused = 0; was_start = (btns & CELL_PAD_CTRL_START) != 0; }
      else {
        #define KD(vk) ((GetAsyncKeyState(vk) & 0x8000) != 0)
        u16 b = btns;
        if (paused && KD(VK_RETURN) && !KD(VK_ESCAPE)) b &= (u16)~CELL_PAD_CTRL_START;
        const int st = (b & CELL_PAD_CTRL_START) != 0;
        if (st && !was_start) { paused = !paused; mv = 0; mv_t = now; }
        was_start = st;
        if (paused) {   /* ~60 degrees of looking within 250 ms = playing again */
            if (now - mv_t > 250) { mv = 0; mv_t = now; }
            mv += labs(mdx) + labs(mdy);
            if (mv > 600) paused = 0;
        }
        { static int was = 0;
          if (paused != was && said < 40) { said++; printf("[controls] online match: pause menu keys %s\n", paused ? "on" : "off"); }
          was = paused; }
        if (paused) {
            btns = b;
            if (KD(VK_UP) || KD('W')) btns |= CELL_PAD_CTRL_UP;
            if (KD(VK_DOWN) || KD('S')) btns |= CELL_PAD_CTRL_DOWN;
            if (KD(VK_LEFT) || KD('A')) btns |= CELL_PAD_CTRL_LEFT;
            if (KD(VK_RIGHT) || KD('D')) btns |= CELL_PAD_CTRL_RIGHT;
            u16 kc = 0;
            if (KD(VK_RETURN)) kc |= CELL_PAD_CTRL_CROSS;
            if (KD(VK_BACK)) kc |= CELL_PAD_CTRL_CIRCLE;
            btns |= pad_kb_confirm(kc);
            krx = kry = 0;   /* arrows bound to looking: the d-pad only */
            menu_raw = 1;
        }
        #undef KD
      } }
    if (g_rfom_space_start && (GetAsyncKeyState(VK_SPACE) & 0x8000)) btns |= CELL_PAD_CTRL_START;   /* v160v */
    /* v186: the front end's first-run screens (initial setup, notices) say
     * "Press the SPACE bar" -- the relabelled Start prompt -- but only Enter
     * worked there (new-player test). In the front-end exe Space also presses Start. */
    { static int fe3 = -1;
      if (fe3 < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
                     const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
                     fe3 = _stricmp(b, "ResistanceFoM.exe") ? 0 : 1; }
      if (fe3 && !s_fe_level && (GetAsyncKeyState(VK_SPACE) & 0x8000)) btns |= CELL_PAD_CTRL_START; }   /* v185: not in an online match (Space = jump) */
    btns = pad_aim_hold(0, btns, menu_raw);
    btns = pad_hold_toggle(0, btns, menu_raw || kbm_driving);
    hs->buttons   = menu_raw ? btns : kbm_unswap(btns);   /* v152: undo the in-game button swaps for the keyboard */
    g_rfom_use_kbm = interact;
    hs->connected = 1;
    hs->analog_lx = (u8)(lx < 0 ? 0 : lx > 0 ? 255 : 128);
    hs->analog_ly = (u8)(ly < 0 ? 0 : ly > 0 ? 255 : 128);
    if (krx || kry) {
        hs->analog_rx = (u8)(krx < 0 ? 0 : krx > 0 ? 255 : 128);
        hs->analog_ry = (u8)(kry < 0 ? 0 : kry > 0 ? 255 : 128);
    } else {
        static kbm_stick_carry carry_x, carry_y;   /* sub-step carry per axis (kbm_stick.h) */
        hs->analog_rx = kbm_mouse_axis(fx, &carry_x);
        hs->analog_ry = kbm_mouse_axis(fy, &carry_y);
    }
    {   /* PORT_KBM_WHEEL (kbm_stick.h kbm_wheel_step): the weapon wheel's direction */
        const int wm = fe2_game ? kbm_wheel_mode() : 0;
        unsigned char wx = 128, wy = 128;
        const int wkx = lx < 0 ? -1 : lx > 0 ? 1 : 0, wky = ly < 0 ? -1 : ly > 0 ? 1 : 0;
        /* driving (vehicle input code ran < 200 ms ago): E/R2 is the throttle, never the wheel */
        const int driving = g_rfom_drive_ms && now - g_rfom_drive_ms < 200;
        if (driving) { s_kbm_wheel.menu = 1; s_kbm_wheel.live = 0; }   /* a hold that saw driving stays ignored */
        const int on = wm && kbm_wheel_step(&s_kbm_wheel, wheel_key, wheel_menu || driving, (double)mdx, (double)mdy, wkx, wky,
                                            (unsigned long long)now, s_pad0_deliv, 100.0, 150, &wx, &wy);
        if (!wm) s_kbm_wheel.down = s_kbm_wheel.live = 0;
        if (on) {
            hs->analog_lx = wx; hs->analog_ly = wy;
            if (wm == 1 && g_ml_mode && !krx && !kry) { hs->analog_rx = wx; hs->analog_ry = wy; }
            static int said = 0;
            if (!said) { said = 1; printf("[controls] weapon wheel: mouse / movement keys pick the slot (PORT_KBM_WHEEL=0 turns this off)\n"); }
        }
        g_kbm_wheel_look_off = on;
    }
    hs->analog_rx = kbm_drive_rx(drive_steer, hs->analog_rx);
    if (g_aimtest_on && g_aimtest_rx) { hs->analog_rx = (u8)(128 + g_aimtest_rx); krx = g_aimtest_rx; }   /* PAD_AIM_TEST_RX: a turning stick */
    g_ml_fed_rx = (int)hs->analog_rx - 128; g_ml_fed_ry = (int)hs->analog_ry - 128;
    g_ml_rs_keys = (krx || kry); g_ml_kbm_ms = GetTickCount64();
    hs->trigger_l2 = (u8)((btns & CELL_PAD_CTRL_L2) ? 255 : 0);
    hs->trigger_r2 = (u8)((btns & CELL_PAD_CTRL_R2) ? 255 : 0);
    hs->press_up       = (btns & CELL_PAD_CTRL_UP)       ? 255 : 0;
    hs->press_down     = (btns & CELL_PAD_CTRL_DOWN)     ? 255 : 0;
    hs->press_left     = (btns & CELL_PAD_CTRL_LEFT)     ? 255 : 0;
    hs->press_right    = (btns & CELL_PAD_CTRL_RIGHT)    ? 255 : 0;
    hs->press_triangle = (btns & CELL_PAD_CTRL_TRIANGLE) ? 255 : 0;
    hs->press_circle   = (btns & CELL_PAD_CTRL_CIRCLE)   ? 255 : 0;
    hs->press_cross    = (btns & CELL_PAD_CTRL_CROSS)    ? 255 : 0;
    hs->press_square   = (btns & CELL_PAD_CTRL_SQUARE)   ? 255 : 0;
    hs->press_l1       = (btns & CELL_PAD_CTRL_L1)       ? 255 : 0;
    hs->press_r1       = (btns & CELL_PAD_CTRL_R1)       ? 255 : 0;

    { static int said = 0;
      if (!said && btns) { said = 1;
          printf("[cellPad] keyboard+mouse active on port 0 (no XInput device)\n");
          fflush(stdout); } }
}
