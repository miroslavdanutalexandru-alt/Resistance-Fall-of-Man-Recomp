/*
 * ps3recomp - cellPad HLE implementation
 *
 * Reads real gamepad input from the host and translates to PS3 pad format.
 *
 * Backend selection:
 *   - Windows default: XInput (no extra dependencies)
 *   - Everywhere else / if PS3RECOMP_PAD_USE_SDL2 is defined: SDL2 GameController
 *
 * Define PS3RECOMP_PAD_USE_SDL2 to force SDL2 backend on Windows.
 */

#include <time.h>
#include "cellPad.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "../../runtime/platform/win32_compat.h"   /* GetTickCount64 on POSIX */
#include "../../runtime/ppu/ppu_memory.h"   /* GUEST_PTR, vm_write*: guest EA -> host */
#include "ps3emu/log_first.h"
#include "ps3emu/port_pc_extras.h"   /* rumble / stick / hold-toggle / background-input logic */
#include "kbm_stick.h"                 /* mouse -> stick: deadzone-aware, sub-step carry */
#include "pad_squircle.h"              /* PAD_SQUIRCLE: round gate -> DS3-like square range */
#include "kbm_drive.h"                 /* W/S/A/D -> R2/L2/right stick while driving (issue #14) */

/* PAD_CLOCK=flips: PAD_SCRIPT and PAD_STICK times count guest flips instead of
 * wall-clock seconds. A loaded machine runs a title at a third of its usual
 * frame rate, and a wall-clock schedule then presses START on the logos; a
 * flip schedule replays the same screens however slow the run is. */
extern u32 cellGcm_flip_request_count(void);
static double pad_clock(unsigned long long t0_ms)
{
    static int flips = -1;
    if (flips < 0) { const char* e = getenv("PAD_CLOCK"); flips = e && !strcmp(e, "flips"); }
    return flips ? (double)cellGcm_flip_request_count()
                 : (double)(GetTickCount64() - t0_ms) / 1000.0;
}

/* ---------------------------------------------------------------------------
 * Backend selection
 * -----------------------------------------------------------------------*/

#if defined(PS3RECOMP_PAD_USE_SDL2)
  #define PAD_BACKEND_SDL2  1
  #define PAD_BACKEND_XINPUT 0
#elif defined(_WIN32)
  #define PAD_BACKEND_SDL2  0
  #define PAD_BACKEND_XINPUT 1
#else
  #define PAD_BACKEND_SDL2  1
  #define PAD_BACKEND_XINPUT 0
#endif

#if PAD_BACKEND_XINPUT
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <xinput.h>
  #pragma comment(lib, "xinput.lib")
#endif

/* stubs.cpp stamps this every gameplay frame (the hero update); pad_sdl3.c PAD_ADAPTIVE_TRIGGERS uses it. */
volatile unsigned long long g_port_play_ms = 0;

/* SDL3 gamepads (libs/input/pad_sdl3.c), the default when built in; XInput is
 * the fallback. PAD_BACKEND = sdl3 (default) | xinput. */
#if PAD_BACKEND_XINPUT && defined(PS3RECOMP_PAD_SDL3)
  #define PAD_HAVE_SDL3 1
  #include "pad_sdl3.h"
  #include "pad_logic.h"
#else
  #define PAD_HAVE_SDL3 0
#endif

#if PAD_BACKEND_SDL2
  #include <SDL2/SDL.h>
#endif

/* ---------------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/

#define PAD_MAX_HOST_PORTS  4  /* XInput supports max 4; SDL may support more */

typedef struct {
    int  connected;
    u16  buttons;           /* CELL_PAD_CTRL_* bitmask */
    u8   analog_lx;         /* 0-255, center=128 */
    u8   analog_ly;
    u8   analog_rx;
    u8   analog_ry;
    u8   trigger_l2;        /* 0-255 */
    u8   trigger_r2;        /* 0-255 */
    /* Pressure-sensitive face buttons (0-255) */
    u8   press_right;
    u8   press_left;
    u8   press_up;
    u8   press_down;
    u8   press_triangle;
    u8   press_circle;
    u8   press_cross;
    u8   press_square;
    u8   press_l1;
    u8   press_r1;
} PadHostState;
#include "pad_merge.h"   /* PAD_MERGE: all controllers -> player 1 */
volatile unsigned long long g_pad_inj_until = 0;
volatile u32 g_pad_inj_btn = 0, g_pad_inj_sticks = 0x80808080u;
volatile u32 g_pad_inj_clear = 0;   /* buttons forced UP while injecting (movie skip: a held Cross/Start would hide the pulse) */

static int           s_pad_initialized = 0;
static u32           s_max_connect = 0;
static u32           s_port_setting[CELL_PAD_MAX_PORT_NUM];
static PadHostState  s_host_state[PAD_MAX_HOST_PORTS];
/* Per-port "a report has arrived since your last read" flag; see cellPadGetData. */
static int s_data_fresh[PAD_MAX_HOST_PORTS];
static volatile unsigned s_pad0_deliv;   /* reports port 0 handed to the game (kbm_wheel_step) */

#if PAD_BACKEND_SDL2
static SDL_GameController* s_sdl_controllers[PAD_MAX_HOST_PORTS];
static int s_sdl_inited = 0;
#endif

/* Host backend in use: 0 XInput (or the SDL2 build), 1 SDL3. Chosen once, on first use. */
static int s_backend = -1;
/* Controller slot feeding each port (SDL3: ports take the connected
 * controllers in connection order; XInput: port i = XInput slot i). */
static int s_port_slot[PAD_MAX_HOST_PORTS] = { 0, 1, 2, 3 };
#if PAD_HAVE_SDL3
static PadxState s_sdl_snap[PADX_SLOTS];      /* last SDL3 snapshot, per slot */
static volatile int s_pad_nswap = -1;         /* PAD_NINTENDO_SWAP */
static volatile int s_pad_lightbar = -1;      /* PAD_LIGHTBAR */
/* Gyro aiming (SDL3; DualShock 4, DualSense, Switch Pro, Joy-Con)
 *   PAD_GYRO=0|1|aim        off (default) / always / only while zoomed in (aiming down the sights)
 *   PAD_GYRO_SENS=<x>       camera degrees per degree the controller turns (default 2)
 *   PAD_GYRO_INVERT_Y=1     invert the vertical gyro
 *   PAD_GYRO_SPACE=local|player  turn about the controller's own axis (default) or
 *                           about gravity, so a flat or upright pad both yaw left/right
 *   PAD_GYRO_CALIBRATE=0    skip learning the resting bias at connect (keep the pad
 *                           still for a second when it connects or gyro is turned on)
 * On foot the gyro feeds the look code directly, like the mouse (stubs.cpp,
 * cellpad_gyro_take); elsewhere (vehicles) it adds to the right stick. */
static volatile int s_gyro_mode = -1;        /* 0 off, 1 on, 2 while aiming */
static volatile double s_gyro_sens = 2.0;
static volatile int s_gyro_inv = 0, s_gyro_space = 0, s_gyro_cal = 1;
static double s_gyro_stick_dps = 360.0, s_gyro_stick_adz = 0.20;
static volatile unsigned long long s_gyro_direct_ms = 0;   /* cellpad_gyro_take last served port 0 */
static unsigned long long s_gyro_take_ms = 0;
/* PC remaster: PAD_SIXAXIS=1 (default off) feeds the controller's real motion sensors into the Sixaxis words
 * of cellPadGetData (SENSOR_X/Y/Z/G) instead of the resting values, so the game's own tilt / shake prompts work
 * on a DualShock 4 / DualSense / Switch Pro / Joy-Con / Steam Deck (SDL3 backend). Scale as on a DualShock 3:
 * 512 = 0, 113 counts per g; the yaw gyro 123 counts per 90 deg/s. */
static int s_pad_sixaxis = -1;   /* -1 = not read yet; cellpad_set_pad_opt("PAD_SIXAXIS") switches it live */
static int pad_sixaxis_on(void)
{
    if (s_pad_sixaxis < 0) { const char* e = getenv("PAD_SIXAXIS"); s_pad_sixaxis = e && *e && *e != '0'; }
    return s_pad_sixaxis;
}
static u16 pad_sensor_word(double v)
{
    const long w = lround(v);
    return (u16)(w < 0 ? 0 : w > 1023 ? 1023 : w);
}
static void pad_gyro_apply_cfg(void)
{
    padx_motion_config(pad_sixaxis_on());
    padx_gyro_config(s_gyro_mode > 0, s_gyro_sens, s_gyro_inv, s_gyro_space, s_gyro_cal);
}
static void pad_gyro_init(void)
{
    if (s_gyro_mode >= 0) return;
    const char* e;
    s_gyro_mode = padl_gyro_mode(getenv("PAD_GYRO"));
    if ((e = getenv("PAD_GYRO_SENS")) && *e) { const double v = atof(e); if (v >= 0.05 && v <= 20.0) s_gyro_sens = v; }
    if ((e = getenv("PAD_GYRO_INVERT_Y")) && *e && *e != '0') s_gyro_inv = 1;
    if ((e = getenv("PAD_GYRO_SPACE")) && *e) s_gyro_space = (*e == 'p' || *e == 'P' || *e == 'w' || *e == 'W') ? 1 : 0;
    if ((e = getenv("PAD_GYRO_CALIBRATE")) && *e == '0') s_gyro_cal = 0;
    if ((e = getenv("PAD_GYRO_STICK_DPS")) && *e) { const double v = atof(e); if (v >= 30.0 && v <= 2000.0) s_gyro_stick_dps = v; }
    if (s_pad_nswap < 0) { e = getenv("PAD_NINTENDO_SWAP"); s_pad_nswap = (e && *e && *e != '0') ? 1 : 0; }
    if (s_pad_lightbar < 0) { e = getenv("PAD_LIGHTBAR"); s_pad_lightbar = (e && *e == '0') ? 0 : 1; }
    printf("[cellPad] gyro: %s, sensitivity %.2f%s, %s space%s\n",
           s_gyro_mode == 0 ? "off" : s_gyro_mode == 1 ? "on" : "while aiming", s_gyro_sens,
           s_gyro_inv ? ", inverted Y" : "", s_gyro_space ? "player" : "local",
           s_gyro_cal ? ", calibrates at connect" : "");
}
/* stubs.cpp / the menu atlas: Nintendo prompts show A for Cross when the face buttons are swapped by label */
int cellpad_nintendo_swap(void)
{
    if (s_pad_nswap < 0) { const char* e = getenv("PAD_NINTENDO_SWAP"); return e && *e && *e != '0'; }
    return s_pad_nswap > 0;
}
#else
int cellpad_nintendo_swap(void) { return 0; }
#endif

/* ---------------------------------------------------------------------------
 * Rumble (cellPadSetActDirect)
 *
 * A DualShock 3 has two motors: the small one (motor[0]) is on or off, the
 * large one (motor[1]) takes 0-255. A title sets them and they stay that way
 * until it sets them again; some titles only call when the value changes.
 * SDL's rumble runs for a duration instead, so the last request per port is
 * kept and renewed from the pad poll while it is non-zero. If the title stops
 * polling (a hang, a closed window), the motors stop within
 * PAD_RUMBLE_HOLD_MS. Large -> the host's low-frequency motor, small -> the
 * high-frequency one, which is how DualShock 4, DualSense and Xbox pads are
 * laid out too.
 * -------------------------------------------------------------------------*/

#define PAD_RUMBLE_HOLD_MS     1000   /* one SDL request lasts this long ... */
#define PAD_RUMBLE_RENEW_MS     400   /* ... and is renewed this often */

typedef struct {
    u16 lo, hi;                 /* what the host motors were last asked for */
    unsigned long long sent_ms; /* when (pad_now_ms), 0 = nothing to renew */
} PadRumble;
static PadRumble s_rumble[PAD_MAX_HOST_PORTS];

static unsigned long long pad_now_ms(void);

/* The two host motor levels (0-65535) for a PS3 actuator request, scaled by PAD_RUMBLE=<0..100|off>
 * (percent, default 100; also the F9 menu, cellpad_set_pad_opt "PAD_RUMBLE"). */
static volatile int s_pad_rumble_pct = -1;
static void pad_rumble_levels(u8 small_on, u8 large, u16* lo, u16* hi)
{
    if (s_pad_rumble_pct < 0) {
        s_pad_rumble_pct = pcx_parse_pct(getenv("PAD_RUMBLE"), 100, 0, 100);
        if (s_pad_rumble_pct != 100) printf("[cellPad] rumble strength %d%%\n", s_pad_rumble_pct);
    }
    *lo = pcx_rumble_scale((u16)(large * 257u), s_pad_rumble_pct);
    *hi = pcx_rumble_scale(small_on ? 0xFFFFu : 0u, s_pad_rumble_pct);
}

/* ---------------------------------------------------------------------------
 * XInput backend
 * -----------------------------------------------------------------------*/

#if PAD_BACKEND_XINPUT

/* Deadzone for analog sticks (same as XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) */
#define PAD_STICK_DEADZONE  7849
#define PAD_TRIGGER_THRESHOLD 30

static u8 pad_xinput_stick_to_u8(short raw, short deadzone)
{
    float normalized;
    if (raw > deadzone)
        normalized = (float)(raw - deadzone) / (float)(32767 - deadzone);
    else if (raw < -deadzone)
        normalized = (float)(raw + deadzone) / (float)(32767 - deadzone);
    else
        normalized = 0.0f;

    /* Map -1.0..1.0 to 0..255 with center at 128 */
    int val = (int)(normalized * 127.0f) + 128;
    if (val < 0) val = 0;
    if (val > 255) val = 255;
    return (u8)val;
}

/* Keyboard fallback for port 0.
 *
 * The only backend here is XInput, so on a machine with no controller plugged
 * in a title gets a pad that is reported present and never presses anything --
 * it can be watched but not played. That is what The Simpsons Arcade Game hit:
 * it reached its attract loop and no input existed to start a game.
 *
 * Only fills in for port 0, only when XInput found nothing there, so a real
 * controller always wins and nothing changes for a port that has one. Keys are
 * read only while a window of THIS process is in the foreground, so typing in
 * another application does not drive the game. Set PAD_NO_KEYBOARD=1 to
 * disable it entirely.
 *
 * Arrows = d-pad, Z/X/A/S = cross/circle/square/triangle, Q/W = L1/R1,
 * 1/2 = L2/R2, Enter = START, Tab = SELECT. The left stick mirrors the d-pad
 * so a title that reads the stick instead is playable too. */
#ifdef _WIN32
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

enum { KA_NONE = 0, KA_BTN, KA_LS_UP, KA_LS_DOWN, KA_LS_LEFT, KA_LS_RIGHT,
       KA_RS_UP, KA_RS_DOWN, KA_RS_LEFT, KA_RS_RIGHT, KA_INTERACT, KA_WEAPON };
/* Remaster: WEAPON1..WEAPON9 pick the Nth weapon the hero carries (in the
 * game's own next-weapon order), WEAPON_LAST the one held before (10). A press stores N here; project/stubs.cpp
 * (rfom_weapon_key_apply) takes it on the game thread. RFOM_WEAPON_KEYS=1
 * binds the number keys 1-9 to them, replacing what controls.txt puts there. */
volatile long g_rfom_weapon_req = 0;
typedef struct { int vk; int act; u16 btn; } KbmBind;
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
        ClipCursor(NULL);
        InterlockedExchange(&g_kbm_mouse_dx, 0); InterlockedExchange(&g_kbm_mouse_dy, 0);
        InterlockedExchange(&g_kbm_wheel, 0);
        return;
    }

    /* Mouse capture toggle (edge-triggered). */
    { static int was = 0; int down = (GetAsyncKeyState(s_kbm_toggle_vk) & 0x8000) != 0;
      if (down && !was) { g_kbm_capture = !g_kbm_capture;
          printf("[controls] mouse %s\n", g_kbm_capture ? "captured" : "released"); }
      was = down; }
    if (g_kbm_capture && g_kbm_hwnd) {
        RECT rc; POINT c;
        if (GetClientRect((HWND)g_kbm_hwnd, &rc)) {
            c.x = (rc.left + rc.right) / 2; c.y = (rc.top + rc.bottom) / 2;
            ClientToScreen((HWND)g_kbm_hwnd, &c);
            RECT one = { c.x, c.y, c.x + 1, c.y + 1 };
            ClipCursor(&one);
        }
    } else ClipCursor(NULL);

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
    int dual_rmb = 0; u16 dual_mmb_btns = 0;
    unsigned weapon_down = 0;
    { static int en = -1;
      if (en < 0) { const char* e = getenv("RFOM_KBM_DUAL_PISTOL_RMB"); en = (e && atoi(e) == 0) ? 0 : 1; }
      const ULONGLONG tn = GetTickCount64();
      if (en && g_kbm_capture && g_rfom_dualpistol_ms && tn - g_rfom_dualpistol_ms < 250 &&
          !(g_rfom_drive_ms && tn - g_rfom_drive_ms < 200)) {
          for (int i = 0; i < s_kbm_n; i++)
              if (s_kbm[i].vk == VK_MBUTTON && s_kbm[i].act == KA_BTN) dual_mmb_btns |= s_kbm[i].btn;
          if (dual_mmb_btns) {
              dual_rmb = 1;
              static int said = 0;
              if (!said) { said = 1; printf("[controls] Reapers: right mouse = left gun (RFOM_KBM_DUAL_PISTOL_RMB)\n"); }
          }
      } }
    for (int i = 0; i < s_kbm_n; i++) {
        int vk = s_kbm[i].vk, down;
        if (dual_rmb && vk == VK_RBUTTON) continue;   /* its own binding is replaced below */
        if (vk == KBM_WHEEL_UP) down = wheel_up_frames > 0;
        else if (vk == KBM_WHEEL_DOWN) down = wheel_dn_frames > 0;
        else if ((vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2) && !g_kbm_capture) down = 0;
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
    if (dual_rmb && (GetAsyncKeyState(VK_RBUTTON) & 0x8000)) btns |= dual_mmb_btns;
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
#endif

static int s_xi_present[PAD_MAX_HOST_PORTS];
/* PAD_DEADZONE / PAD_CURVE: radial deadzone, then |v|^curve, direction kept. Y flipped as above (256 - y). */
static void pad_stick_radial(short rx, short ry, u8* ox, u8* oy)
{
    const double x = rx / 32767.0, y = ry / 32767.0;
    const double m = sqrt(x * x + y * y);
    double sx = 0.0, sy = 0.0;
    if (m > s_pad_dz && m > 1e-6) {
        const double t = pcx_stick_mag((float)m, (float)s_pad_dz, (float)s_pad_outer, (float)s_pad_anti, (float)s_pad_curve);
        sx = x / m * t; sy = y / m * t;
        pad_squircle(&sx, &sy, pad_squircle_factor());   /* PAD_SQUIRCLE=0: off */
    }
    int vx = (int)(sx * 127.0) + 128, vy = (int)(sy * 127.0) + 128;
    vx = vx < 0 ? 0 : vx > 255 ? 255 : vx; vy = vy < 0 ? 0 : vy > 255 ? 255 : vy;
    *ox = (u8)vx; *oy = (u8)(256 - vy);
}
/* PORT_PAD_MODERN_AIM: see s_pad_modern_aim. Never the squircle. */
static void pad_stick_modern(short rx, short ry, u8* ox, u8* oy)
{
    const double x = rx / 32767.0, y = ry / 32767.0;
    const double m = sqrt(x * x + y * y);
    const double dz = s_pad_modern_dz >= 0.0 ? s_pad_modern_dz : PAD_STICK_DEADZONE / 32767.0;
    double sx = 0.0, sy = 0.0;
    if (m > dz && m > 1e-6) {
        double t = pcx_stick_mag((float)m, (float)dz, (float)s_pad_outer, 0.0f, 1.0f);
        t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
        /* anti-deadzone on the final speed, after the curve */
        const double g = s_pad_anti + (1.0 - s_pad_anti) * pow(t, s_pad_modern_curve);
        pad_modern_aim(x / m, y / m, g, 1.0, s_pad_modern_game, &sx, &sy);
    }
    int vx = (int)lround(sx * 127.0) + 128, vy = (int)lround(sy * 127.0) + 128;
    vx = vx < 0 ? 0 : vx > 255 ? 255 : vx; vy = vy < 0 ? 0 : vy > 255 ? 255 : vy;
    *ox = (u8)vx; *oy = (u8)(256 - vy);
}
/* One controller's XInput-style state -> PS3 buttons, sticks and pressure.
 * Also runs the remap hook (g_port_xi_hook) on it. */
static void pad_xgp_to_state(int i, XINPUT_GAMEPAD* gp, PadHostState* x)
{
    x->connected = 1;
    { void (*h)(int, void*) = g_port_xi_hook; if (h) h(i, gp); }

    /* Map XInput buttons to PS3 CELL_PAD_CTRL_* */
    u16 btns = 0;
    if (gp->wButtons & XINPUT_GAMEPAD_BACK)           btns |= CELL_PAD_CTRL_SELECT;
    if (gp->wButtons & XINPUT_GAMEPAD_LEFT_THUMB)     btns |= CELL_PAD_CTRL_L3;
    if (gp->wButtons & XINPUT_GAMEPAD_RIGHT_THUMB)    btns |= CELL_PAD_CTRL_R3;
    if (gp->wButtons & XINPUT_GAMEPAD_START)          btns |= CELL_PAD_CTRL_START;
    if (gp->wButtons & XINPUT_GAMEPAD_DPAD_UP)        btns |= CELL_PAD_CTRL_UP;
    if (gp->wButtons & XINPUT_GAMEPAD_DPAD_RIGHT)     btns |= CELL_PAD_CTRL_RIGHT;
    if (gp->wButtons & XINPUT_GAMEPAD_DPAD_DOWN)      btns |= CELL_PAD_CTRL_DOWN;
    if (gp->wButtons & XINPUT_GAMEPAD_DPAD_LEFT)      btns |= CELL_PAD_CTRL_LEFT;
    pad_feat_init();
    if (s_pad_trig_dz > 0) {                             /* PAD_TRIGGER_DEADZONE */
        gp->bLeftTrigger = (u8)pcx_trigger_dz(gp->bLeftTrigger, s_pad_trig_dz);
        gp->bRightTrigger = (u8)pcx_trigger_dz(gp->bRightTrigger, s_pad_trig_dz);
    }
    if (gp->bLeftTrigger > PAD_TRIGGER_THRESHOLD)     btns |= CELL_PAD_CTRL_L2;
    if (gp->bRightTrigger > PAD_TRIGGER_THRESHOLD)    btns |= CELL_PAD_CTRL_R2;
    if (gp->wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER)  btns |= CELL_PAD_CTRL_L1;
    if (gp->wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) btns |= CELL_PAD_CTRL_R1;
    if (gp->wButtons & XINPUT_GAMEPAD_Y)              btns |= CELL_PAD_CTRL_TRIANGLE;
    if (gp->wButtons & XINPUT_GAMEPAD_B)              btns |= CELL_PAD_CTRL_CIRCLE;
    if (gp->wButtons & XINPUT_GAMEPAD_A)              btns |= CELL_PAD_CTRL_CROSS;
    if (gp->wButtons & XINPUT_GAMEPAD_X)              btns |= CELL_PAD_CTRL_SQUARE;

    pad_feat_init();
    x->buttons = btns;

    /* Analog sticks. PS3 Y axis is inverted vs XInput (up = 0). Reflect about
     * 128 (256 - x), NOT 255 - x: the latter turns a centered stick into 127,
     * whose bits (0x7F) alias SELECT+START and can make the guest self-exit.
     * (via sagemono, PR #42) */
    if (s_pad_dz >= 0.0) {
        pad_stick_radial(gp->sThumbLX, gp->sThumbLY, &x->analog_lx, &x->analog_ly);
        pad_stick_radial(gp->sThumbRX, gp->sThumbRY, &x->analog_rx, &x->analog_ry);
    } else if (pad_squircle_factor() > 0) {
        /* PAD_SQUIRCLE (default 4000): round deadzone + squircle, as RPCS3 and the
         * GoW: Ascension recomp do; PAD_SQUIRCLE=0 = the per-axis conversion below. */
        pad_stick_squircle_u8(gp->sThumbLX, gp->sThumbLY, PAD_STICK_DEADZONE / 32767.0, pad_squircle_factor(), &x->analog_lx, &x->analog_ly);
        pad_stick_squircle_u8(gp->sThumbRX, gp->sThumbRY, PAD_STICK_DEADZONE / 32767.0, pad_squircle_factor(), &x->analog_rx, &x->analog_ry);
    } else {
    x->analog_lx = pad_xinput_stick_to_u8(gp->sThumbLX, PAD_STICK_DEADZONE);
    x->analog_ly = (u8)(256 - pad_xinput_stick_to_u8(gp->sThumbLY, PAD_STICK_DEADZONE));
    x->analog_rx = pad_xinput_stick_to_u8(gp->sThumbRX, PAD_STICK_DEADZONE);
    x->analog_ry = (u8)(256 - pad_xinput_stick_to_u8(gp->sThumbRY, PAD_STICK_DEADZONE));
    }
    if (s_pad_modern_aim)
        pad_stick_modern(gp->sThumbRX, gp->sThumbRY, &x->analog_rx, &x->analog_ry);

    /* Triggers */
    x->trigger_l2 = gp->bLeftTrigger;
    x->trigger_r2 = gp->bRightTrigger;

    /* Pressure-sensitive buttons: XInput has digital only, so 0 or 255 */
    x->press_up       = (btns & CELL_PAD_CTRL_UP)       ? 255 : 0;
    x->press_down     = (btns & CELL_PAD_CTRL_DOWN)     ? 255 : 0;
    x->press_left     = (btns & CELL_PAD_CTRL_LEFT)     ? 255 : 0;
    x->press_right    = (btns & CELL_PAD_CTRL_RIGHT)    ? 255 : 0;
    x->press_triangle = (btns & CELL_PAD_CTRL_TRIANGLE) ? 255 : 0;
    x->press_circle   = (btns & CELL_PAD_CTRL_CIRCLE)   ? 255 : 0;
    x->press_cross    = (btns & CELL_PAD_CTRL_CROSS)    ? 255 : 0;
    x->press_square   = (btns & CELL_PAD_CTRL_SQUARE)   ? 255 : 0;
    x->press_l1       = (btns & CELL_PAD_CTRL_L1)       ? 255 : 0;
    x->press_r1       = (btns & CELL_PAD_CTRL_R1)       ? 255 : 0;
}
/* PAD_BACKGROUND_INPUT: every connected controller port neutral while unfocused. Runs after each
 * controller poll whether or not port 0 has a controller (co-op: player 2 may be the only one). */
static void pad_bg_neutral(int allowed)
{
    if (allowed) return;
    for (int p = 0; p < PAD_MAX_HOST_PORTS; p++) {
        PadHostState* hs = &s_host_state[p];
        if (!hs->connected) continue;
        memset(hs, 0, sizeof *hs);
        hs->connected = 1;
        hs->analog_lx = hs->analog_ly = hs->analog_rx = hs->analog_ry = 128;
    }
}
/* Port 0's controller: Aim hold (PAD_AIM_HOLD), and its buttons for the PC code. */
static void pad_port0_post(void)
{
    PadHostState* x = &s_host_state[0];
    const int menu = g_rfom_play_ms == 0 || GetTickCount64() - g_rfom_play_ms > 500;
    x->buttons = pad_aim_hold(1, x->buttons, menu);
    { const u16 was = x->buttons;
      x->buttons = pad_hold_toggle(1, x->buttons, menu);
      if ((was ^ x->buttons) & CELL_PAD_CTRL_L2) x->trigger_l2 = (x->buttons & CELL_PAD_CTRL_L2) ? 255 : 0; }
    g_rfom_pad_btns0 = x->buttons;
}
static int pad_coop_ports(void);
static void pad_poll_xinput(void)
{
    /* XInputGetState on an empty slot is slow (it probes the device stack), and
     * this runs every 4 ms: empty slots are re-probed once a second, which is
     * still hot-plug -- a pad plugged in is picked up within a second. */
    /* XInput presence is tracked apart from s_host_state.connected: the keyboard
     * path marks port 0 connected every frame, which used to defeat the retry
     * throttle and log "disconnected" on every 4 ms poll. */
    static ULONGLONG s_retry[PAD_MAX_HOST_PORTS];
    /* The XInput slot's own presence, for the throttle and the log. s_xi_present[0]
     * means "player 1 has a controller", which PAD_MERGE sets from any slot: an
     * empty slot 0 must still be throttled then, not re-probed every poll. */
    static int s_xi_slot[PAD_MAX_HOST_PORTS];
    const ULONGLONG tnow = GetTickCount64();
    const int merge = pad_merge_enabled();
    const int nports = merge ? PAD_MAX_HOST_PORTS : pad_coop_ports();   /* PAD_MERGE: poll them all */
    /* PAD_MERGE: the merge sees only the slots read in THIS sweep, each converted into a zeroed
     * state. s_host_state[] may hold a throttled slot's old reading, the previous merge, or the
     * keyboard snapshot pad_poll_keyboard writes to port 0 -- none of which is a controller. */
    PadHostState fresh[PAD_MAX_HOST_PORTS];
    if (merge) memset(fresh, 0, sizeof fresh);
    for (int i = 0; i < nports; i++) {
        XINPUT_STATE state;
        memset(&state, 0, sizeof(state));

        if (!s_xi_slot[i] && s_retry[i] && tnow < s_retry[i]) { s_xi_present[i] = 0; continue; }
        DWORD result = XInputGetState((DWORD)i, &state);
        if (result != ERROR_SUCCESS) {
            if (s_xi_slot[i] || !s_retry[i])
                printf("[cellPad] controller %d %s\n", i, s_retry[i] ? "disconnected" : "not present");
            s_xi_slot[i] = s_xi_present[i] = 0;
            s_host_state[i].connected = 0;
            s_retry[i] = tnow + 1000;
            continue;
        }
        if (!s_xi_slot[i] && s_retry[i]) printf("[cellPad] controller %d connected\n", i);
        s_xi_slot[i] = s_xi_present[i] = 1;
        s_retry[i] = tnow + 1000;

        pad_xgp_to_state(i, &state.Gamepad, merge ? &fresh[i] : &s_host_state[i]);
    }
    if (merge) {   /* PAD_MERGE=1: every controller drives player 1 */
        PadHostState m;
        s_xi_present[0] = pad_merge_states(fresh, PAD_MAX_HOST_PORTS, &m) > 0;
        s_host_state[0] = m;
        for (int i = 1; i < PAD_MAX_HOST_PORTS; i++) s_host_state[i].connected = 0;
    }
    pad_bg_neutral(pad_bg_input_ok());
    if (s_xi_present[0]) pad_port0_post();
}

/* Local co-op (the game's own split-screen: a controller on port 1-3 presses START to join).
 * It is off unless asked for: with it off the game sees one player, however many controllers (or a
 * tool's virtual copies of one) are plugged in, and player 1 is whichever controller was used last.
 *   PAD_COOP=1            local co-op: extra controllers reach the game on ports 1-3 (also on when
 *                         PAD_P2_CONTROLLER is set and PAD_COOP isn't set at all); PAD_COOP=0 (the
 *                         launcher's Off) or empty: always off, only port 0 (player 1)
 *   PAD_P2_CONTROLLER=n   player 2 (port 1) uses controller n (1-8; SDL3, like PAD_P1_CONTROLLER) */
static int s_coop_init = 0, s_coop_on = 0, s_coop_p2 = -1;
static void pad_coop_init(void)
{
    if (s_coop_init) return;
    s_coop_init = 1;
    const char* e;
    if ((e = getenv("PAD_P2_CONTROLLER")) && *e >= '1' && *e <= '8') s_coop_p2 = *e - '1';
    if ((e = getenv("PAD_COOP"))) s_coop_on = *e && *e != '0';   /* the launcher writes 0 / 1 */
    else s_coop_on = s_coop_p2 >= 0;
    if (!s_coop_on) s_coop_p2 = -1;
    if (s_coop_on)
        printf("[cellPad] local co-op: on, player 2 = %s%d\n",
               s_coop_p2 >= 0 ? "controller " : "next controller ", s_coop_p2 >= 0 ? s_coop_p2 + 1 : 0);
    else
        printf("[cellPad] local co-op: off (PAD_COOP=1 turns it on); player 1 = the controller used last\n");
}
static int pad_coop_ports(void) { pad_coop_init(); return s_coop_on ? PAD_MAX_HOST_PORTS : 1; }
/* Port order of the connected controller slots: player 1 = want (PAD_P1_CONTROLLER) or the first one
 * that is not player 2's, player 2 = p2 (PAD_P2_CONTROLLER), then the rest in connection order.
 * A pinned player 2 stays on port 1: with no controller for player 1, order[0] = -1 (port 0 empty).
 * One player (last != NULL, co-op off, no PAD_P1_CONTROLLER): player 1 is the controller used last.
 * *last keeps it between calls; busy[i] = controller i is being used right now (pad_sdl3_busy). It
 * moves only to a controller used while the current one is idle, so a mirror pressing the same
 * buttons as the real pad at the same time never takes it; an unplugged one passes it on. */
static void pad_coop_order(const int* conn, const int* busy, int nslots, int want, int p2, int* last,
                           int* order, int* n_out)
{
    int used[16] = { 0 }, n = 0;
    if (nslots > 16) nslots = 16;
    if (want >= nslots || (want >= 0 && !conn[want])) want = -1;
    if (p2 >= nslots || (p2 >= 0 && !conn[p2]) || p2 == want) p2 = -1;
    if (last && want < 0) {
        const int was = (*last >= 0 && *last < nslots && conn[*last]) ? *last : -1;
        int cur = was;
        if (busy && (cur < 0 || !busy[cur]))
            for (int i = 0; i < nslots; i++)
                if (i != cur && conn[i] && busy[i]) {
                    cur = i;
                    if (was >= 0) printf("[cellPad] player 1 <- controller %d (used last)\n", i + 1);
                    break;
                }
        if (cur < 0) for (int i = 0; i < nslots; i++) if (conn[i]) { cur = i; break; }
        *last = want = cur;
    }
    if (want < 0) for (int i = 0; i < nslots; i++) if (conn[i] && i != p2) { want = i; break; }
    if (want >= 0) { order[n++] = want; used[want] = 1; }
    else if (p2 >= 0) order[n++] = -1;
    if (p2 >= 0) { order[n++] = p2; used[p2] = 1; }
    for (int i = 0; i < nslots; i++) if (conn[i] && !used[i]) order[n++] = i;
    *n_out = n;
}

#if PAD_HAVE_SDL3
/* Gyro may turn the view right now? (PAD_GYRO=aim: only while zoomed in /
 * aiming down the sights; never while the quit prompt / PC menus hold the
 * game's input.) */
static int pad_gyro_gate(void)
{
    if (g_rfom_input_block || s_gyro_mode <= 0 || !pad_bg_input_ok()) return 0;   /* PAD_BACKGROUND_INPUT */
    if (s_gyro_mode == 2 && !rfom_is_zoomed()) return 0;
    return 1;
}
/* Gyro as extra right-stick deflection while the look code is not taking it
 * directly (vehicles, turrets). */
static void pad_gyro_poll(void)
{
    if (s_gyro_mode <= 0) return;
    const int sl = s_port_slot[0];
    if (sl < 0 || sl >= PADX_SLOTS || !s_sdl_snap[sl].has_gyro || !s_xi_present[0]) return;
    double y = 0.0, pt = 0.0;
    padx_gyro_rate(sl, &y, &pt);
    if (GetTickCount64() - s_gyro_direct_ms < 150 || !pad_gyro_gate()) return;
    double sx, sy;
    padg_rate_to_stick(y, pt, s_gyro_stick_dps, s_gyro_stick_adz, &sx, &sy);
    if (sx == 0.0 && sy == 0.0) return;
    PadHostState* hs = &s_host_state[0];
    int rx = (int)hs->analog_rx + (int)lround(sx * 127.0), ry = (int)hs->analog_ry + (int)lround(sy * 127.0);
    hs->analog_rx = (u8)(rx < 0 ? 0 : rx > 255 ? 255 : rx);
    hs->analog_ry = (u8)(ry < 0 ? 0 : ry > 255 ? 255 : ry);
}
/* Is this controller being used right now? A button, a trigger, or a stick pushed past half way
 * (resting stick drift doesn't count). */
static int pad_sdl3_busy(const PadxState* s)
{
    if (!s->connected) return 0;
    if (s->buttons || s->lt > 64 || s->rt > 64) return 1;
    const int a[4] = { s->lx, s->ly, s->rx, s->ry };
    for (int k = 0; k < 4; k++) if (a[k] < -16384 || a[k] > 16384) return 1;
    return 0;
}
/* SDL3: the input thread's snapshot, through the same conversion and remap
 * hook as XInput. Ports take the connected controllers in connection order
 * (port 0 = PAD_P1_CONTROLLER=n if that one is connected; with co-op off, the one used last). */
static void pad_poll_sdl3(void)
{
    static int conn[PADX_SLOTS], want = -2, last = -1;
    if (want == -2) { const char* e = getenv("PAD_P1_CONTROLLER"); want = (e && *e >= '1' && *e <= '8') ? *e - '1' : -1; }
    padx_snapshot(s_sdl_snap);
    for (int i = 0; i < PADX_SLOTS; i++) {
        const int c = s_sdl_snap[i].connected;
        if (c && !conn[i]) printf("[cellPad] controller %d connected (SDL3: %s)\n", i + 1, s_sdl_snap[i].name);
        if (!c && conn[i]) printf("[cellPad] controller %d disconnected\n", i + 1);
        conn[i] = c;
    }
    int order[PADX_SLOTS], n = 0;
    { int cn[PADX_SLOTS], busy[PADX_SLOTS];
      const int live = pad_bg_input_ok();   /* PAD_BACKGROUND_INPUT: no switching from another window */
      for (int i = 0; i < PADX_SLOTS; i++) { cn[i] = s_sdl_snap[i].connected; busy[i] = live && pad_sdl3_busy(&s_sdl_snap[i]); }
      const int single = pad_coop_ports() == 1 && !pad_merge_enabled();
      pad_coop_order(cn, busy, PADX_SLOTS, want, single ? -1 : s_coop_p2, single ? &last : NULL, order, &n); }
    if (!pad_merge_enabled() && n > pad_coop_ports()) n = pad_coop_ports();
    for (int p = 0; p < PAD_MAX_HOST_PORTS; p++) {
        PadHostState* hs = &s_host_state[p];
        if (p >= n || order[p] < 0) { s_port_slot[p] = -1; s_xi_present[p] = 0; hs->connected = 0; continue; }
        const PadxState* s = &s_sdl_snap[order[p]];
        s_port_slot[p] = order[p];
        s_xi_present[p] = 1;
        XINPUT_GAMEPAD gp;
        gp.wButtons = s->buttons;
        gp.bLeftTrigger = s->lt; gp.bRightTrigger = s->rt;
        gp.sThumbLX = s->lx; gp.sThumbLY = s->ly; gp.sThumbRX = s->rx; gp.sThumbRY = s->ry;
        pad_xgp_to_state(p, &gp, hs);
    }
    if (pad_merge_enabled()) {   /* PAD_MERGE=1: every controller drives player 1 */
        PadHostState m;
        s_xi_present[0] = pad_merge_states(s_host_state, PAD_MAX_HOST_PORTS, &m) > 0;
        s_host_state[0] = m;
        for (int i = 1; i < PAD_MAX_HOST_PORTS; i++) { s_host_state[i].connected = 0; s_xi_present[i] = 0; }
    }
    pad_bg_neutral(pad_bg_input_ok());
    if (s_xi_present[0]) pad_port0_post();
    pad_gyro_poll();
    /* player LED / light bar: the controller playing is player 1's colour */
    for (int sl = 0; sl < PADX_SLOTS; sl++)
        if (s_sdl_snap[sl].connected) padx_set_player(sl, sl == s_port_slot[0] ? 0 : -1, s_pad_lightbar);
}
#endif

/* Pick the host backend once (any thread; the first caller does it). */
static void pad_backend_choose(void)
{
    static SRWLOCK lk = SRWLOCK_INIT;
    if (s_backend >= 0) return;
    AcquireSRWLockExclusive(&lk);
    if (s_backend < 0) {
        const char* e = getenv("PAD_BACKEND");
        int b = 0;
#if PAD_HAVE_SDL3
        if (e && *e && !_stricmp(e, "sdl2")) printf("[cellPad] PAD_BACKEND=sdl2: SDL2 is not in this build; using SDL3\n");
        if (e && !_stricmp(e, "xinput")) printf("[cellPad] controllers: XInput (PAD_BACKEND=xinput)\n");
        else {
            pad_gyro_init();
            padx_set_nintendo_swap(s_pad_nswap);
            pad_gyro_apply_cfg();
            if (padx_init()) { b = 1; printf("[cellPad] controllers: SDL3 (PAD_BACKEND=xinput for the old XInput path)\n"); }
            else printf("[cellPad] SDL3 could not start: controllers fall back to XInput\n");
        }
#else
        if (e && *e && _stricmp(e, "xinput")) printf("[cellPad] PAD_BACKEND=%s: not in this build; using XInput\n", e);
        printf("[cellPad] controllers: XInput only (this build has no SDL3: DualShock 4 / DualSense need "
               "DS4Windows, DSX or Steam Input; ps3recomp/third_party/SDL3 was missing when it was built)\n");
#endif
        fflush(stdout);
        if (!b) for (int p = 0; p < PAD_MAX_HOST_PORTS; p++) s_port_slot[p] = p;
        s_backend = b;
    }
    ReleaseSRWLockExclusive(&lk);
}

/* All controllers' buttons, XInput bits (A = confirm), the left stick as the
 * d-pad: for the PC menus and prompts (project/rfom_pcextra.cpp), which run
 * outside the game's pad polling. *any_connected = a controller is plugged in.
 * At most every 15 ms; under XInput an empty slot (slow to query) is retried
 * once a second. */
unsigned cellpad_menu_buttons(int* any_connected)
{
    static ULONGLONG next = 0, retry[XUSER_MAX_COUNT]; static int xconn[XUSER_MAX_COUNT];
    static unsigned last = 0; static int lastc = 0;
    pad_backend_choose();
    const ULONGLONG now = GetTickCount64();
    if (now >= next) {
        next = now + 15;
        unsigned b = 0; int c = 0;
#if PAD_HAVE_SDL3
        if (s_backend == 1) {
            PadxState st[PADX_SLOTS];
            padx_peek(st);
            for (int i = 0; i < PADX_SLOTS; i++) {
                if (!st[i].connected) continue;
                c = 1;
                b |= st[i].buttons;
                if (st[i].ly > 20000) b |= XINPUT_GAMEPAD_DPAD_UP;
                if (st[i].ly < -20000) b |= XINPUT_GAMEPAD_DPAD_DOWN;
                if (st[i].lx < -20000) b |= XINPUT_GAMEPAD_DPAD_LEFT;
                if (st[i].lx > 20000) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
            }
        } else
#endif
        for (DWORD i = 0; i < XUSER_MAX_COUNT; i++) {
            if (!xconn[i] && now < retry[i]) continue;
            XINPUT_STATE xst;
            xconn[i] = XInputGetState(i, &xst) == ERROR_SUCCESS;
            if (!xconn[i]) { retry[i] = now + 1000; continue; }
            c = 1;
            b |= xst.Gamepad.wButtons;
            if (xst.Gamepad.sThumbLY > 20000) b |= XINPUT_GAMEPAD_DPAD_UP;
            if (xst.Gamepad.sThumbLY < -20000) b |= XINPUT_GAMEPAD_DPAD_DOWN;
            if (xst.Gamepad.sThumbLX < -20000) b |= XINPUT_GAMEPAD_DPAD_LEFT;
            if (xst.Gamepad.sThumbLX > 20000) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
        }
        last = b; lastc = c;
    }
    if (any_connected) *any_connected = lastc;
    return last;
}

/* Gyro for the direct look code (project/stubs.cpp, like the mouse): the
 * camera turn in degrees since the last call (+ = right / down). Returns 1
 * while gyro aiming is on for port 0's controller -- the caller then owns it
 * and the right-stick fallback stands down for 150 ms -- 0 when there is none
 * (SDL3 off, no gyro, keyboard in use). */
int cellpad_gyro_active(void)
{
#if PAD_HAVE_SDL3
    if (s_backend != 1 || s_gyro_mode <= 0 || g_rfom_input_kbm) return 0;
    const int sl = s_port_slot[0];
    return sl >= 0 && sl < PADX_SLOTS && s_sdl_snap[sl].connected && s_sdl_snap[sl].has_gyro;
#else
    return 0;
#endif
}
/* PAD_TURN_BOOST=<deg/s>: the right stick held at the edge (not zoomed) ramps in extra turn speed
 * over 0.35 s, added to the camera by the look code (stubs.cpp) like gyro turning. */
static int pad_turn_boost_take(double* yaw_deg)
{
    static PcxTurnBoost tb; static unsigned long long last;
    pad_feat_init();
    if (s_pad_turn_boost <= 0 || g_rfom_input_block || g_rfom_input_kbm || !s_xi_present[0] || !s_host_state[0].connected) {
        tb.held_ms = 0; last = 0; return 0;
    }
    const unsigned long long now = GetTickCount64();
    const unsigned dt = (last && now - last < 150) ? (unsigned)(now - last) : 0;
    last = now;
    const PadHostState* hs = &s_host_state[0];
    const float x = ((int)hs->analog_rx - 128) / 127.0f;
    const float f = pcx_turn_boost(&tb, rfom_is_zoomed() ? 0.0f : x, dt, 1.0f, 350);
    if (f > 0.0f && dt) *yaw_deg += (x < 0 ? -1.0 : 1.0) * f * s_pad_turn_boost * dt / 1000.0;
    return 1;
}
int cellpad_gyro_take(double* yaw_deg, double* pitch_deg)
{
    *yaw_deg = *pitch_deg = 0.0;
    const int boost = pad_turn_boost_take(yaw_deg);
#if PAD_HAVE_SDL3
    if (!cellpad_gyro_active()) return boost;
    const int sl = s_port_slot[0];
    const unsigned long long now = GetTickCount64();
    s_gyro_direct_ms = now;
    double y, pt;
    padx_gyro_take(sl, &y, &pt);
    /* turning gathered while the look code was not running is dropped */
    const int stale = now - s_gyro_take_ms > 150;
    s_gyro_take_ms = now;
    if (stale || !pad_gyro_gate()) return 1;
    *yaw_deg += y; *pitch_deg = pt;
    return 1;
#else
    return boost;
#endif
}
/* In-game PC menu: live changes to the gyro / light bar / Nintendo options
 * (keys as in settings.ini: gyro, gyrosens, gyroinvy, gyrospace, gyrocal,
 * lightbar, nswap). */
void cellpad_set_pad_opt(const char* key, const char* v)
{
    if (!v) v = "";
    pad_feat_init();
    /* PC extras (ps3emu/port_pc_extras.h): keys as the env names */
    if (!_stricmp(key, "PAD_RUMBLE")) { s_pad_rumble_pct = pcx_parse_pct(v, 100, 0, 100); return; }
    if (!_stricmp(key, "PAD_TRIGGER_DEADZONE")) { s_pad_trig_dz = pcx_parse_pct(v, 0, 0, 90); return; }
    if (!_stricmp(key, "PAD_TURN_BOOST")) { s_pad_turn_boost = pcx_parse_pct(v, 0, 0, 360); return; }
    if (!_stricmp(key, "PORT_PAD_MODERN_AIM")) { s_pad_modern_aim = (*v && *v != '0'); return; }
    if (!_stricmp(key, "PORT_PAD_MODERN_CURVE")) { s_pad_modern_curve = pad_modern_curve_parse(v, s_pad_modern_game); return; }
    if (!_stricmp(key, "PORT_PAD_MODERN_DZ")) { s_pad_modern_dz = *v ? pcx_parse_pct(v, 24, 0, 50) / 100.0 : -1.0; return; }
    if (!_stricmp(key, "PAD_CROUCH_MODE")) { s_pad_crouch_mode = pcx_btn_mode(v); return; }
    if (!_stricmp(key, "PAD_BACKGROUND_INPUT")) { s_pad_bg_mode = pcx_bg_mode(v); return; }
    if (!_stricmp(key, "background") || !_stricmp(key, "focus")) { s_pad_bg_run = pcx_bg_keeps_running(v); return; }   /* the PC menu's "In the background" (old key: focus) */
    if (!_stricmp(key, "PAD_OUTER_DEADZONE") || !_stricmp(key, "PAD_ANTI_DEADZONE")) {
        const double d = pcx_parse_pct(v, 0, 0, 50) / 100.0;
        if (!_stricmp(key, "PAD_OUTER_DEADZONE")) s_pad_outer = d; else s_pad_anti = d;
        if ((s_pad_outer > 0.0 || s_pad_anti > 0.0) && s_pad_dz < 0.0) s_pad_dz = 7849.0 / 32767.0;
        return;
    }
#if PAD_HAVE_SDL3
    pad_gyro_init();
    if (!_stricmp(key, "gyro")) s_gyro_mode = padl_gyro_mode(v);
    else if (!_stricmp(key, "gyrosens")) { const double d = atof(v); s_gyro_sens = (d >= 0.05 && d <= 20.0) ? d : 2.0; }
    else if (!_stricmp(key, "gyroinvy")) s_gyro_inv = (*v && *v != '0');
    else if (!_stricmp(key, "gyrospace")) s_gyro_space = (*v == 'p' || *v == 'P');
    else if (!_stricmp(key, "gyrocal")) { const int was = s_gyro_cal; s_gyro_cal = *v != '0'; if (s_gyro_cal && !was) padx_gyro_recalibrate(); }
    else if (!_stricmp(key, "lightbar")) s_pad_lightbar = *v != '0';
    else if (!_stricmp(key, "nswap")) { s_pad_nswap = (*v && *v != '0'); padx_set_nintendo_swap(s_pad_nswap); }
    else if (!_stricmp(key, "PAD_SIXAXIS")) s_pad_sixaxis = (*v && *v != '0');
    else if (!_stricmp(key, "PAD_ADAPTIVE_TRIGGERS")) padx_trig_config(*v && *v != '0');
    pad_gyro_apply_cfg();
#else
    (void)key; (void)v;
#endif
}

static void pad_init_backend(void)
{
    /* XInput needs no explicit init; SDL3 starts its input thread here */
    pad_backend_choose();
}

static void pad_shutdown_backend(void)
{
#if PAD_HAVE_SDL3
    if (s_backend == 1) for (int i = 0; i < PADX_SLOTS; i++) padx_set_rumble(i, 0, 0);
#endif
    memset(s_rumble, 0, sizeof s_rumble);
}

#endif /* PAD_BACKEND_XINPUT */

/* ---------------------------------------------------------------------------
 * SDL2 backend
 * -----------------------------------------------------------------------*/

#if PAD_BACKEND_SDL2

static u8 pad_sdl_axis_to_u8(int raw)
{
    /* SDL axis: -32768..32767 -> 0..255 with center at 128 */
    int val = ((raw + 32768) * 255) / 65535;
    if (val < 0) val = 0;
    if (val > 255) val = 255;
    return (u8)val;
}

static u8 pad_sdl_trigger_to_u8(int raw)
{
    /* SDL trigger: 0..32767 -> 0..255 */
    int val = (raw * 255) / 32767;
    if (val < 0) val = 0;
    if (val > 255) val = 255;
    return (u8)val;
}

/* Send port i's rumble state to its controller, with a fresh duration. */
static void pad_sdl_rumble_send(int i)
{
    SDL_GameController* gc = s_sdl_controllers[i];
    if (!gc) return;
    PadRumble* r = &s_rumble[i];
    const int on = r->lo || r->hi;
    SDL_GameControllerRumble(gc, r->lo, r->hi, on ? PAD_RUMBLE_HOLD_MS : 0);
    r->sent_ms = on ? pad_now_ms() : 0;
}

static void pad_poll_sdl2(void)
{
    SDL_GameControllerUpdate();

    for (int i = 0; i < PAD_MAX_HOST_PORTS; i++) {
        if (!s_sdl_controllers[i]) {
            /* Try to open newly connected controllers */
            if (SDL_IsGameController(i)) {
                s_sdl_controllers[i] = SDL_GameControllerOpen(i);
            }
        }

        SDL_GameController* gc = s_sdl_controllers[i];
        if (!gc || !SDL_GameControllerGetAttached(gc)) {
            s_host_state[i].connected = 0;
            if (gc) {
                SDL_GameControllerClose(gc);
                s_sdl_controllers[i] = NULL;
            }
            memset(&s_rumble[i], 0, sizeof s_rumble[i]);
            continue;
        }

        s_host_state[i].connected = 1;

        /* Keep a rumble the title set going (see PAD_RUMBLE_HOLD_MS). */
        if (s_rumble[i].sent_ms && pad_now_ms() - s_rumble[i].sent_ms >= PAD_RUMBLE_RENEW_MS)
            pad_sdl_rumble_send(i);

        u16 btns = 0;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK))          btns |= CELL_PAD_CTRL_SELECT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSTICK))     btns |= CELL_PAD_CTRL_L3;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSTICK))    btns |= CELL_PAD_CTRL_R3;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START))         btns |= CELL_PAD_CTRL_START;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP))       btns |= CELL_PAD_CTRL_UP;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT))    btns |= CELL_PAD_CTRL_RIGHT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN))     btns |= CELL_PAD_CTRL_DOWN;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT))     btns |= CELL_PAD_CTRL_LEFT;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  btns |= CELL_PAD_CTRL_L1;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) btns |= CELL_PAD_CTRL_R1;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y))             btns |= CELL_PAD_CTRL_TRIANGLE;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B))             btns |= CELL_PAD_CTRL_CIRCLE;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A))             btns |= CELL_PAD_CTRL_CROSS;
        if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X))             btns |= CELL_PAD_CTRL_SQUARE;

        /* Triggers via axis */
        int lt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        int rt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        if (lt > 3000) btns |= CELL_PAD_CTRL_L2;
        if (rt > 3000) btns |= CELL_PAD_CTRL_R2;

        s_host_state[i].buttons = btns;

        /* Analog sticks */
        s_host_state[i].analog_lx = pad_sdl_axis_to_u8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX));
        s_host_state[i].analog_ly = pad_sdl_axis_to_u8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY));
        s_host_state[i].analog_rx = pad_sdl_axis_to_u8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX));
        s_host_state[i].analog_ry = pad_sdl_axis_to_u8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY));

        /* Triggers */
        s_host_state[i].trigger_l2 = pad_sdl_trigger_to_u8(lt);
        s_host_state[i].trigger_r2 = pad_sdl_trigger_to_u8(rt);

        /* Pressure: SDL has digital buttons, so 0 or 255 */
        s_host_state[i].press_up       = (btns & CELL_PAD_CTRL_UP)       ? 255 : 0;
        s_host_state[i].press_down     = (btns & CELL_PAD_CTRL_DOWN)     ? 255 : 0;
        s_host_state[i].press_left     = (btns & CELL_PAD_CTRL_LEFT)     ? 255 : 0;
        s_host_state[i].press_right    = (btns & CELL_PAD_CTRL_RIGHT)    ? 255 : 0;
        s_host_state[i].press_triangle = (btns & CELL_PAD_CTRL_TRIANGLE) ? 255 : 0;
        s_host_state[i].press_circle   = (btns & CELL_PAD_CTRL_CIRCLE)   ? 255 : 0;
        s_host_state[i].press_cross    = (btns & CELL_PAD_CTRL_CROSS)    ? 255 : 0;
        s_host_state[i].press_square   = (btns & CELL_PAD_CTRL_SQUARE)   ? 255 : 0;
        s_host_state[i].press_l1       = (btns & CELL_PAD_CTRL_L1)       ? 255 : 0;
        s_host_state[i].press_r1       = (btns & CELL_PAD_CTRL_R1)       ? 255 : 0;
    }
}

static void pad_init_backend(void)
{
    if (!s_sdl_inited) {
        if (SDL_WasInit(SDL_INIT_GAMECONTROLLER) == 0) {
            SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
        }
        s_sdl_inited = 1;
    }
    memset(s_sdl_controllers, 0, sizeof(s_sdl_controllers));

    /* Open any controllers already connected */
    int num = SDL_NumJoysticks();
    for (int i = 0; i < num && i < PAD_MAX_HOST_PORTS; i++) {
        if (SDL_IsGameController(i)) {
            s_sdl_controllers[i] = SDL_GameControllerOpen(i);
        }
    }
}

static void pad_shutdown_backend(void)
{
    for (int i = 0; i < PAD_MAX_HOST_PORTS; i++) {
        if (s_sdl_controllers[i]) {
            SDL_GameControllerRumble(s_sdl_controllers[i], 0, 0, 0);
            SDL_GameControllerClose(s_sdl_controllers[i]);
            s_sdl_controllers[i] = NULL;
        }
    }
    memset(s_rumble, 0, sizeof s_rumble);
}

#endif /* PAD_BACKEND_SDL2 */

/* ---------------------------------------------------------------------------
 * Poll dispatcher
 * -----------------------------------------------------------------------*/

/* Re-poll the host at most every PAD_POLL_INTERVAL_MS; serve cached state in
 * between.
 *
 * XInputGetState is a driver call, and on a slot with nothing plugged in it is
 * an expensive one: measured at 97.6 us for a sweep of the 7 host ports on a
 * machine with no controller attached. cellPadGetData ran that sweep on EVERY
 * call, and a guest that polls the pad from a spin loop -- The Simpsons Arcade
 * Game does, in its input stage -- therefore spends its whole main thread
 * inside the input driver.
 *
 * 4 ms is 250 Hz, well above the 60 Hz a title can actually observe (and above
 * a real DualShock 3's own report rate), so no game can tell the difference,
 * including one sampling for button-press edges. */
#define PAD_POLL_INTERVAL_MS 4

static unsigned long long pad_now_ms(void)
{
#ifdef _WIN32
    return (unsigned long long)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ull +
           (unsigned long long)ts.tv_nsec / 1000000ull;
#endif
}

#ifdef _WIN32
/* A Sony controller on the system (USB/Bluetooth HID, vendor 0x054C)? It only
 * reaches XInput through a wrapper (Steam Input, DS4Windows...), so this is how
 * a PlayStation pad is told apart from an Xbox one. Rescanned every 5 s. */
static int pad_sony_present(void)
{
    static ULONGLONG next = 0; static int have = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < next) return have;
    next = now + 5000;
    UINT n = 0; int found = 0;
    if (GetRawInputDeviceList(NULL, &n, sizeof(RAWINPUTDEVICELIST)) == 0 && n && n < 512) {
        RAWINPUTDEVICELIST* l = (RAWINPUTDEVICELIST*)malloc(n * sizeof *l);
        if (l) {
            const UINT got = GetRawInputDeviceList(l, &n, sizeof(RAWINPUTDEVICELIST));
            for (UINT i = 0; i < got && got != (UINT)-1 && !found; i++) {
                if (l[i].dwType != RIM_TYPEHID) continue;
                char nm[512]; UINT sz = sizeof nm;
                if (GetRawInputDeviceInfoA(l[i].hDevice, RIDI_DEVICENAME, nm, &sz) == (UINT)-1) continue;
                nm[sizeof nm - 1] = 0;
                for (char* c = nm; *c; c++) *c = (char)toupper((unsigned char)*c);
                if (strstr(nm, "VID_054C")) found = 1;
            }
            free(l);
        }
    }
    if (found != have) printf("[cellPad] PlayStation controller %s\n", found ? "detected (PS button prompts)" : "gone");
    have = found;
    return have;
}
static volatile int s_glyph_live = -1;   /* the PC menu's choice: 0 auto, 1 Xbox, 2 PlayStation, 3 keys, 4 Nintendo; -1 = RFOM_PAD_GLYPHS */
static int pad_glyph_of(const char* v)
{
    if (!v) return 0;
    if (!_stricmp(v, "xbox")) return 1;
    if (!_stricmp(v, "ps") || !_stricmp(v, "playstation")) return 2;
    if (!_stricmp(v, "keys") || !_stricmp(v, "keyboard")) return 3;
    if (!_stricmp(v, "nintendo") || !_stricmp(v, "switch")) return 4;
    return 0;
}
static int pad_glyph_style(void)   /* 1 = Xbox, 2 = PlayStation, 3 = keyboard keys even with a controller, 4 = Nintendo */
{
    static int force = -1;
    if (force < 0) force = pad_glyph_of(getenv("RFOM_PAD_GLYPHS"));
    const int f = s_glyph_live >= 0 ? s_glyph_live : force;
    if (f) return f;
#if PAD_HAVE_SDL3
    /* SDL3 knows the controller type (Steam Input's virtual pads report the
     * real one): Nintendo pads get the Nintendo labels (A / B / X / Y as printed,
     * following PAD_NINTENDO_SWAP; stubs.cpp, cellpad_nintendo_swap). */
    if (s_backend == 1) {
        static int said = -1;
        const int sl = s_port_slot[0];
        const int t = (sl >= 0 && sl < PADX_SLOTS && s_sdl_snap[sl].connected) ? s_sdl_snap[sl].type : PADX_TYPE_NONE;
        const int m = t == PADX_TYPE_PS ? 2 : t == PADX_TYPE_XBOX ? 1 : t == PADX_TYPE_NINTENDO ? 4 : 0;
        if (m && m != said) { said = m; printf("[cellPad] controller type: %s (%s)\n", m == 2 ? "PlayStation" : m == 4 ? "Nintendo" : "Xbox", s_sdl_snap[sl].name); }
        if (m) return m;
    }
#endif
    return pad_sony_present() ? 2 : 1;
}
/* PC menu (rsx_pc_menu.inc): live button prompts and mouse sensitivity */
void cellpad_set_glyph_pref(const char* v)
{
    s_glyph_live = pad_glyph_of(v);
}
double cellpad_mouse_sens(void) { return s_kbm_sens; }
void cellpad_set_mouse_sens(double s)
{
    if (!(s >= 0.1)) s = 0.1;
    if (s > 4.0) s = 4.0;
    s_kbm_sens = s;
    g_ml_deg_per_count = s_ml_deg * s_kbm_sens;
}
/* Keyboard or mouse used since the last poll? GetLastInputInfo only moves on
 * keyboard/mouse input, so the key scan runs only when it moved. */
static int pad_kbm_activity(void)
{
    static DWORD last_in = 0;
    LASTINPUTINFO li; li.cbSize = sizeof li;
    if (!GetLastInputInfo(&li) || li.dwTime == last_in) return 0;
    last_in = li.dwTime;
    if (!pad_host_window_focused()) return 0;
    for (int vk = 0x01; vk <= 0xFE; vk++) {
        if (vk == 0x07 || (vk >= 0x0A && vk <= 0x0B) || (vk >= VK_F1 && vk <= VK_F24) || vk == VK_SNAPSHOT ||
            vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN) continue;   /* hotkeys don't switch */
        if (GetAsyncKeyState(vk) & 0x8000) return 1;
    }
    /* raw mouse travel since the last poll (fed by the window's WM_INPUT) */
    const long m = labs(g_kbm_mouse_dx) + labs(g_kbm_mouse_dy);
    return m >= 6 || g_kbm_wheel != 0;
}
static int pad_pad_activity(const PadHostState* p)
{
    #define DEFL(v) (abs((int)(v) - 128) > 48)
    return p->buttons || DEFL(p->analog_lx) || DEFL(p->analog_ly) || DEFL(p->analog_rx) || DEFL(p->analog_ry) ||
           p->trigger_l2 > 40 || p->trigger_r2 > 40;
    #undef DEFL
}
/* Port 0 takes the device used last: a connected controller no longer locks
 * the keyboard and mouse out, and prompts follow whichever was touched. */
static int pad_pick_device(void)
{
    static int last = -1;   /* 0 kbm, 1 pad */
    static int was_conn = 0;
    const int conn = s_xi_present[0];
    const int kbm_act = pad_kbm_activity();
    int cur = last;
    if (!conn) cur = 0;
    else if (!was_conn || last < 0) cur = 1;            /* just plugged in: the pad */
    else if (pad_pad_activity(&s_host_state[0])) cur = 1;
    else if (kbm_act) cur = 0;
    was_conn = conn;
    if (cur == 1) {
        /* the keyboard path is idle: drop the mouse travel it would have used */
        InterlockedExchange(&g_kbm_mouse_dx, 0); InterlockedExchange(&g_kbm_mouse_dy, 0);
        InterlockedExchange(&g_kbm_wheel, 0);
        if (last != 1) ClipCursor(NULL);
    }
    const int gs = cur == 0 ? 0 : pad_glyph_style();
    const int dev = gs == 3 ? 0 : gs == 4 ? 3 : gs;   /* "Keyboard keys": key prompts with a controller too; 3 = Nintendo */
    if (dev != g_rfom_prompt_dev || last < 0) {
        g_rfom_prompt_dev = dev;
        InterlockedIncrement(&g_rfom_prompt_gen);
        printf("[prompts] device -> %s\n", dev == 0 ? "keyboard+mouse" : dev == 1 ? "Xbox controller" : dev == 3 ? "Nintendo controller" : "PlayStation controller");
        fflush(stdout);
    }
    last = cur;
    return cur == 0;
}
#endif

static void pad_poll_backend(void)
{
    /* Benign race: two threads may poll in the same tick. That costs one extra
     * sweep, never a missed or stale-forever read. */
    static unsigned long long s_last_ms = 0;
    unsigned long long now = pad_now_ms();
    if (s_last_ms && now - s_last_ms < PAD_POLL_INTERVAL_MS) return;
    s_last_ms = now;
    /* A real pad streams reports at roughly this rate whether or not anything
     * changed, and libpad buffers them; a fresh sweep is a fresh report for
     * every port. cellPadGetData hands each one out exactly once. */
    for (int _i = 0; _i < PAD_MAX_HOST_PORTS; _i++) s_data_fresh[_i] = 1;

#if PAD_BACKEND_XINPUT
    pad_backend_choose();
#if PAD_HAVE_SDL3
    if (s_backend == 1) pad_poll_sdl3(); else
#endif
    pad_poll_xinput();
#elif PAD_BACKEND_SDL2
    pad_poll_sdl2();
#endif
#ifdef _WIN32
    { static int once = 0; if (!once) { once = 1; ctl_extra_load(); } }
    const int use_kbm = pad_pick_device();
    if (use_kbm) g_rfom_pad_btns0 = 0;
    g_rfom_input_kbm = use_kbm;
    if (use_kbm) pad_poll_keyboard();
#endif
    if (g_rfom_input_block) {   /* neutral pads, still connected */
        for (int _i = 0; _i < PAD_MAX_HOST_PORTS; _i++) {
            const int c = s_host_state[_i].connected;
            memset(&s_host_state[_i], 0, sizeof s_host_state[_i]);
            s_host_state[_i].connected = c;
            s_host_state[_i].analog_lx = s_host_state[_i].analog_ly = 128;
            s_host_state[_i].analog_rx = s_host_state[_i].analog_ry = 128;
        }
    }
}

/* ---------------------------------------------------------------------------
 * API implementations
 * -----------------------------------------------------------------------*/

s32 cellPadInit(u32 max_connect)
{
    printf("[cellPad] Init(max_connect=%u)\n", max_connect);

    if (s_pad_initialized)
        return CELL_PAD_ERROR_ALREADY_OPENED;

    /* The bound is the 127-slot pad table, not the 7 ports: larger requests
     * are accepted and clamped. Resistance: Fall of Man asks for 8; rejected,
     * the library stayed closed, every GetInfo failed and the title never
     * polled the pad -- stuck on "Press the START button". */
    if (max_connect == 0 || max_connect > 127)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    s_pad_initialized = 1;
    s_max_connect = max_connect > CELL_PAD_MAX_PORT_NUM ? CELL_PAD_MAX_PORT_NUM : max_connect;
    memset(s_port_setting, 0, sizeof(s_port_setting));
    memset(s_host_state, 0, sizeof(s_host_state));

    pad_init_backend();

    /* Do an initial poll to detect connected controllers */
    pad_poll_backend();

    return CELL_OK;
}

s32 cellPadEnd(void)
{
    printf("[cellPad] End()\n");

    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    pad_shutdown_backend();

    s_pad_initialized = 0;
    s_max_connect = 0;
    return CELL_OK;
}

void cellPad_poll(void)
{
    if (s_pad_initialized) {
        pad_poll_backend();
    }
}

/* HLE args are GUEST effective addresses; guest structs are BIG-ENDIAN. The
 * vm_write helpers from ppu_memory.h translate + byte-swap. (cellPad was
 * written for host pointers and was never actually invoked until its NIDs
 * were fixed.) These used to be redeclared here with a 64-bit address
 * parameter, which conflicts with the header now that it is included. */

volatile u32 g_pad_data_ea0 = 0;   /* v147: guest address of port 0's last GetData buffer (pad watch) */
s32 cellPadGetData(u32 port_no, CellPadData* data_guest)
{
    if (port_no == 0 && data_guest) g_pad_data_ea0 = (u32)(uintptr_t)data_guest;
    if (port_no == 0 && g_rfom_prompt_tick) g_rfom_prompt_tick();
    { static int _once = 0;
      if (!_once++) printf("[cellPad] GetData polling begins (port %u)\n", port_no); }
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    if (port_no >= s_max_connect || !data_guest)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    /* Build in a local host struct, then copy to guest memory big-endian. */
    CellPadData _d; CellPadData* data = &_d;
    memset(data, 0, sizeof(CellPadData));

    /* Poll fresh state */
    pad_poll_backend();

    /* YDKJ_INJECT_PAD: the game's wait loop polls the pad (cellPadSetActDirect /
     * GetData) -- if it's parked on a "press button" prompt after loading, no
     * host input means it waits forever. Inject a real button PULSE (CROSS+START+
     * CIRCLE) so it advances. Legit input simulation, not forged pixels. */
    /* NOTE: cache getenv() -- this runs on every poll from multiple threads, and the
     * uncached version crashed deterministically (varying fault address = race). Every
     * other probe in this tree uses the cached `static int x=-1` pattern; match it. */
    static int  s_inj   = -1;
    static u16  s_btn   = 0x0008u;   /* default START */
    static long s_delay = 3000;
    if (s_inj < 0) {
        s_inj = getenv("YDKJ_INJECT_PAD") ? 1 : 0;
        const char* be = getenv("YDKJ_PAD_BTN");   if (be) s_btn   = (u16)strtoul(be,0,0);
        const char* de = getenv("YDKJ_PAD_DELAY"); if (de) s_delay = strtol(de,0,0);
    }
    /* Gate on WALL-CLOCK, not poll count: the game polls the pad hundreds of thousands
     * of times inside an early wait loop, so any count-based delay fires during init
     * (crash: guest ctr=0x0005F8A0 r3=0 -- button handler on an unconstructed object).
     * YDKJ_PAD_DELAY is now SECONDS to wait before the first injected press. */
    if (s_inj && port_no < PAD_MAX_HOST_PORTS) {
        static long _pc = 0; _pc++;
        /* Cheap counter gate FIRST: clock() is a slow call and this poll loop is hammered
         * by the guest from multiple threads; sampling it every poll perturbs timing. Only
         * consult the clock once every 256 polls, and never after arming. */
        static int     s_armed = 0;
        static clock_t s_t0    = 0;
        if (!s_armed) {
            if ((_pc & 0xFF) == 0) {
                if (!s_t0) s_t0 = clock();
                else if ((double)(clock() - s_t0) / (double)CLOCKS_PER_SEC >= (double)s_delay) s_armed = 1;
            }
            goto skip_inject;
        }
        u16 btn = s_btn; long delay = 0;
        /* Delay past init, then a single clean pulse every ~180 calls (press 15, release 165). */
        if (_pc > delay) {
            long ph = (_pc - delay) % 180;
            if (ph < 15) s_host_state[port_no].buttons |= btn;
            else         s_host_state[port_no].buttons &= ~btn;
            s_host_state[port_no].connected = 1;
        }
    }
skip_inject: ;

    if (port_no >= PAD_MAX_HOST_PORTS || (!s_host_state[port_no].connected && port_no != 0)) {
        goto emit;   /* data stays zeroed -> len=0 */
    }
    /* port 0 is always a valid (virtual) pad; s_host_state[0] is neutral if no
     * physical device, which yields no-buttons-pressed data below. */

    {
    PadHostState* hs = &s_host_state[port_no];
    u32 setting = s_port_setting[port_no];
    /* Resistance port: remote control from the debug console ("pad ..."):
     * buttons and both sticks held until a deadline, on port 0. */
    PadHostState inj;
    { extern volatile unsigned long long g_pad_inj_until; extern volatile u32 g_pad_inj_btn, g_pad_inj_sticks, g_pad_inj_clear;
      extern unsigned long long ps3_ms_now(void);
      if (port_no == 0 && g_pad_inj_until && ps3_ms_now() < g_pad_inj_until) {
          inj = *hs; const u32 st = g_pad_inj_sticks;
          inj.buttons = (u16)((inj.buttons & ~g_pad_inj_clear) | g_pad_inj_btn); inj.connected = 1;
          inj.analog_lx = (u8)(st >> 24); inj.analog_ly = (u8)(st >> 16);
          inj.analog_rx = (u8)(st >> 8);  inj.analog_ry = (u8)st;
          hs = &inj;
      } }

    /* Determine data length based on port settings */
    s32 len = CELL_PAD_LEN_CHANGE_DEFAULT;
    if (setting & CELL_PAD_SETTING_SENSOR_ON)
        len = CELL_PAD_LEN_CHANGE_SENSOR_ON;
    else if (setting & CELL_PAD_SETTING_PRESS_ON)
        len = CELL_PAD_LEN_CHANGE_PRESS_ON;

    data->len = len;
    /* button[0] is reserved and 0 on hardware; button[1] carries the pad mode
     * in its high nibble (0x7) and len/2 in its low one. GH3 drops any packet
     * whose button[0] is non-zero -- with len (8) there, every press was
     * received and thrown away, and "Press any button" never advanced. */
    data->button[0] = 0;
    data->button[1] = (u16)(0x70 | ((len / 2) & 0xF));

    /* Digital buttons. hs->buttons packs both halves into one 16-bit mask
     * (SELECT=bit0..LEFT=bit7 = DIGITAL1; L2=bit8..SQUARE=bit15 = DIGITAL2).
     * Split correctly — writing the whole value into DIGITAL1 with DIGITAL2=0
     * left every face button (cross/circle/triangle/square, L1/L2/R1/R2) dead.
     * (via sagemono, PR #42) */
    data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] = (u16)(hs->buttons & 0xFF);
    data->button[CELL_PAD_BTN_OFFSET_DIGITAL2] = (u16)((hs->buttons >> 8) & 0xFF);
    if (port_no == 0) {   /* what the game read last on port 0 (rfom_menurows logs it with each PC page action) */
        extern volatile u32 g_rfom_pad0_btns;
        g_rfom_pad0_btns = hs->buttons;
    }

    /* PAD_AUTOPRESS: headless bring-up input -- pulse CROSS then START every few
     * seconds of polling so boot screens that wait for input advance without a
     * human at the pad. Env-gated test scaffolding, off by default. */
    { static int s_ap = -1; static unsigned s_apn = 0;
      if (s_ap < 0) s_ap = getenv("PAD_AUTOPRESS") ? 1 : 0;
      if (s_ap && port_no == 0) {
          unsigned ph = s_apn++ % 240;
          if (ph < 12)
              data->button[CELL_PAD_BTN_OFFSET_DIGITAL2] |= 0x40;   /* CROSS */
          else if (ph >= 120 && ph < 132)
              data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] |= 0x08;   /* START */
      } }

    /* PAD_SCRIPT="<sec>:<mask>,<sec>:<mask>,..." -- press a NAMED button at a
     * given wall-clock second (or flip, under PAD_CLOCK=flips), each held ~250 ms. PAD_AUTOPRESS only pulses
     * CROSS and START, which is enough to clear a "press start" screen but not
     * to navigate a menu: You Don't Know Jack needs DOWN to move off its name
     * field before CROSS means anything. Masks are CELL_PAD_CTRL_* packed as
     * (DIGITAL2 << 8) | DIGITAL1: START 0x0008, UP 0x0010, DOWN 0x0040,
     * LEFT 0x0080, RIGHT 0x0020, CROSS 0x4000, CIRCLE 0x2000, TRIANGLE 0x1000.
     * Legit input simulation on the same footing as PAD_AUTOPRESS/PAD_STICK. */
    { static int s_sc = -1;
      static struct { double t; unsigned mask; } ev[256]; static int n_ev = 0;
      static unsigned long long t0 = 0;   /* not ULONGLONG: this builds on POSIX too */
      if (s_sc < 0) {
          s_sc = 0;
          const char* e = getenv("PAD_SCRIPT");
          if (e && *e) {
              s_sc = 1; t0 = GetTickCount64();
              const char* p = e;
              while (*p && n_ev < 256) {
                  double t = strtod(p, (char**)&p);
                  if (*p == ':') p++;
                  unsigned m = (unsigned)strtoul(p, (char**)&p, 0);
                  ev[n_ev].t = t; ev[n_ev].mask = m; n_ev++;
                  while (*p == ',' || *p == ' ') p++;
              }
              printf("[cellPad] PAD_SCRIPT: %d event(s)%s\n", n_ev,
                     *p ? " -- TRUNCATED at 256, the rest are ignored" : "");
          }
      }
      if (s_sc && port_no == 0) {
          double now = pad_clock(t0);
          /* Latch, do not window. A fixed time window is missed whenever the
           * title stops polling the pad for longer than the window (it does
           * exactly that on a loading screen), so the press silently never
           * happens. Fire on the first poll at or after the event time and
           * hold it for a fixed number of polls, which is what a real press
           * looks like regardless of poll rate. */
          static int fired[256], held[256];
          for (int i = 0; i < n_ev; i++) {
              if (!fired[i] && now >= ev[i].t) { fired[i] = 1; held[i] = 40; }
              if (held[i] > 0) {
                  held[i]--;
                  data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] |= (u16)(ev[i].mask & 0xFF);
                  data->button[CELL_PAD_BTN_OFFSET_DIGITAL2] |= (u16)((ev[i].mask >> 8) & 0xFF);
                  static int said[256];
                  if (!said[i]) { said[i] = 1;
                      printf("[cellPad] PAD_SCRIPT t=%.1fs press 0x%04X\n", ev[i].t, ev[i].mask); }
              }
          }
      } }

    /* PAD_FILE=<path> -- closed-loop input. Each poll, if the file holds a
     * button mask (same encoding as PAD_SCRIPT), press it for a fixed number
     * of polls and empty the file. A driver outside the process can then look
     * at the log or a frame dump, decide which screen the title is on, and
     * write the next button -- which a fixed time schedule cannot do, because
     * a menu system with several screens wanders when driven blind.
     *
     *   echo 0x0008 > pad.txt    # START
     *   echo 0x4000 > pad.txt    # CROSS
     *   echo 0x0040 4 > pad.txt  # DOWN for 4 polls (menus auto-repeat a
     *                            # long hold; the default is 40)
     */
    { static int s_pf = -1; static char pf_path[512];
      static unsigned held_mask = 0; static int held_n = 0;
      if (s_pf < 0) { const char* e = getenv("PAD_FILE");
                      s_pf = (e && *e) ? 1 : 0;
                      if (s_pf) { strncpy(pf_path, e, sizeof pf_path - 1); pf_path[sizeof pf_path - 1] = 0; } }
      if (s_pf && port_no == 0) {
          if (held_n <= 0) {
              FILE* f = fopen(pf_path, "rb");
              if (f) {
                  char buf[64]; buf[0] = 0;
                  if (fgets(buf, sizeof buf, f)) {
                      char* rest;
                      unsigned m = (unsigned)strtoul(buf, &rest, 0);
                      int n = (int)strtol(rest, 0, 0);
                      if (m) { held_mask = m; held_n = n > 0 ? n : 40;
                               printf("[cellPad] PAD_FILE press 0x%04X\n", m); fflush(stdout); }
                  }
                  fclose(f);
                  if (held_n > 0) { FILE* w = fopen(pf_path, "wb"); if (w) fclose(w); }
              }
          }
          if (held_n > 0) { held_n--;
              data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] |= (u16)(held_mask & 0xFF);
              data->button[CELL_PAD_BTN_OFFSET_DIGITAL2] |= (u16)((held_mask >> 8) & 0xFF); }
      } }

    /* Analog sticks */
    /* PAD_STICK="lx,ly,rx,ry" (0-255, 128 = centred): hold the analog sticks at
     * fixed positions. Rubber Ducky drives its camera from the sticks and never
     * moves on its own, so with no host pad the view is frozen wherever it
     * started -- which can leave the subject of the demo off-screen or too far
     * away to make out. Legit input simulation, same footing as YDKJ_INJECT_PAD. */
    { static int s_st = -1;
      static unsigned char s_v[4] = {128,128,128,128};
      /* Optional 5th/6th fields: the seconds the hold starts and ends, so the menus
       * before gameplay are not driven by it (PAD_STICK="128,0,128,128,300,320"). */
      static double s_from = 0, s_until = 1e30; static unsigned long long s_t0 = 0;
      if (!s_t0) s_t0 = GetTickCount64();
      if (s_st < 0) { const char* e = getenv("PAD_STICK");
        s_st = e ? 1 : 0;
        if (e) { int a=128,b=128,c=128,d=128;
                 sscanf(e, "%d,%d,%d,%d,%lf,%lf", &a,&b,&c,&d,&s_from,&s_until);
                 s_v[0]=(unsigned char)a; s_v[1]=(unsigned char)b;
                 s_v[2]=(unsigned char)c; s_v[3]=(unsigned char)d; } }
      if (s_st && pad_clock(s_t0) >= s_from && pad_clock(s_t0) < s_until) { hs->analog_lx = s_v[0]; hs->analog_ly = s_v[1];
                  hs->analog_rx = s_v[2]; hs->analog_ry = s_v[3];
                  hs->connected = 1; }
      /* PAD_SWEEP=<seconds per step>: walk the sticks through a fixed set of
       * deflections instead of holding one. Guessing a single stick position and
       * re-running costs ~5 minutes a try; a sweep answers "can input move the
       * camera anywhere useful" in one run, and the frame dumps say which step
       * paid off. Steps: centre, each left-stick direction, then each right. */
      { static int sw = -1; static clock_t t0 = 0;
        if (sw < 0) { const char* e = getenv("PAD_SWEEP");
                      sw = e ? atoi(e) : 0; if (sw < 0) sw = 0; }
        if (sw) {
            static const unsigned char steps[9][4] = {
                {128,128,128,128},
                {128,  0,128,128}, {128,255,128,128},
                {  0,128,128,128}, {255,128,128,128},
                {128,128,128,  0}, {128,128,128,255},
                {128,128,  0,128}, {128,128,255,128},
            };
            if (!t0) t0 = clock();
            long el = (long)((double)(clock() - t0) / (double)CLOCKS_PER_SEC);
            int k = (int)((el / (sw > 0 ? sw : 1)) % 9);
            hs->analog_lx = steps[k][0]; hs->analog_ly = steps[k][1];
            hs->analog_rx = steps[k][2]; hs->analog_ry = steps[k][3];
            hs->connected = 1;
            { static int lastk = -1;
              if (k != lastk) { lastk = k;
                fprintf(stderr, "[PADSWEEP] step %d: l=(%u,%u) r=(%u,%u)%c", k,
                        steps[k][0], steps[k][1], steps[k][2], steps[k][3], 10); } }
        } } }
    data->button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X] = hs->analog_rx;
    data->button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y] = hs->analog_ry;
    if (port_no == 0) {
        pad_aim_center(&data->button[CELL_PAD_BTN_OFFSET_DIGITAL1], &data->button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X],
                       &data->button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y]);
        /* Issue #2: a Start / Select press during play (the pause menu / documents) for the present pass */
        static int pmenu = 0;
        const int mb = (data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] & (CELL_PAD_CTRL_START | CELL_PAD_CTRL_SELECT)) != 0;
        if (mb && !pmenu) { const ULONGLONG n = GetTickCount64(); if (g_rfom_play_ms && n - g_rfom_play_ms < 100) g_rfom_menu_press_ms = n; }
        pmenu = mb;
    }
    data->button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X]  = hs->analog_lx;
    data->button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y]  = hs->analog_ly;

    /* Pressure-sensitive buttons (only meaningful if PRESS_ON) */
    if (setting & CELL_PAD_SETTING_PRESS_ON) {
        data->button[CELL_PAD_BTN_OFFSET_PRESS_RIGHT]    = hs->press_right;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_LEFT]     = hs->press_left;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_UP]       = hs->press_up;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_DOWN]     = hs->press_down;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_TRIANGLE] = hs->press_triangle;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_CIRCLE]   = hs->press_circle;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_CROSS]    = hs->press_cross;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_SQUARE]   = hs->press_square;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_L1]       = hs->press_l1;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_R1]       = hs->press_r1;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_L2]       = hs->trigger_l2;
        data->button[CELL_PAD_BTN_OFFSET_PRESS_R2]       = hs->trigger_r2;
        /* A button whose digital bit is set reads full pressure. Injected
         * input (PAD_FILE/PAD_SCRIPT/PAD_AUTOPRESS, keyboard) only sets the
         * digital bits, and the host values above zeroed any pressure it had
         * written -- so a title keying its menus off the pressure words (GH3,
         * Tornado Outbreak's title screen) never saw the press. */
        static const struct { u8 word; u8 bit; u8 off; } pm[] = {
            { CELL_PAD_BTN_OFFSET_DIGITAL1, 0x20, CELL_PAD_BTN_OFFSET_PRESS_RIGHT },
            { CELL_PAD_BTN_OFFSET_DIGITAL1, 0x80, CELL_PAD_BTN_OFFSET_PRESS_LEFT },
            { CELL_PAD_BTN_OFFSET_DIGITAL1, 0x10, CELL_PAD_BTN_OFFSET_PRESS_UP },
            { CELL_PAD_BTN_OFFSET_DIGITAL1, 0x40, CELL_PAD_BTN_OFFSET_PRESS_DOWN },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x10, CELL_PAD_BTN_OFFSET_PRESS_TRIANGLE },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x20, CELL_PAD_BTN_OFFSET_PRESS_CIRCLE },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x40, CELL_PAD_BTN_OFFSET_PRESS_CROSS },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x80, CELL_PAD_BTN_OFFSET_PRESS_SQUARE },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x04, CELL_PAD_BTN_OFFSET_PRESS_L1 },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x08, CELL_PAD_BTN_OFFSET_PRESS_R1 },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x01, CELL_PAD_BTN_OFFSET_PRESS_L2 },
            { CELL_PAD_BTN_OFFSET_DIGITAL2, 0x02, CELL_PAD_BTN_OFFSET_PRESS_R2 } };
        for (unsigned k = 0; k < sizeof pm / sizeof pm[0]; k++)
            if ((data->button[pm[k].word] & pm[k].bit) && data->button[pm[k].off] < 255)
                data->button[pm[k].off] = 255;
    }

    /* Sensor data (only meaningful if SENSOR_ON) */
    if (setting & CELL_PAD_SETTING_SENSOR_ON) {
        /* Default sensor values: accelerometer at rest (512 = 1g center) */
        data->button[CELL_PAD_BTN_OFFSET_SENSOR_X] = 512;
        data->button[CELL_PAD_BTN_OFFSET_SENSOR_Y] = 399; /* gravity */
        data->button[CELL_PAD_BTN_OFFSET_SENSOR_Z] = 512;
        data->button[CELL_PAD_BTN_OFFSET_SENSOR_G] = 512;
        if (pad_sixaxis_on() && s_backend == 1 && port_no < PAD_MAX_HOST_PORTS) {
            const int msl = s_port_slot[port_no];
            float ac[3], gy[3];
            if (msl >= 0 && padx_motion(msl, ac, gy)) {
                const double g = 9.80665, dps = 57.29577951308232;
                data->button[CELL_PAD_BTN_OFFSET_SENSOR_X] = pad_sensor_word(512.0 - ac[0] / g * 113.0);
                data->button[CELL_PAD_BTN_OFFSET_SENSOR_Y] = pad_sensor_word(512.0 - ac[1] / g * 113.0);
                data->button[CELL_PAD_BTN_OFFSET_SENSOR_Z] = pad_sensor_word(512.0 - ac[2] / g * 113.0);
                data->button[CELL_PAD_BTN_OFFSET_SENSOR_G] = pad_sensor_word(512.0 - gy[1] * dps * 123.0 / 90.0);
            }
        }
    }
    }  /* end connected block */

emit:
    /* A non-zero len means "here is a CHANGE packet" -- the constant is literally
     * named CELL_PAD_LEN_CHANGE_DEFAULT. Hardware reports len = 0 once the port
     * has nothing new, and titles DRAIN on that: The Simpsons Arcade Game's
     * input stage is
     *
     *     while (cellPadGetData(port, &d) == CELL_OK && d.len > 0) { ... }
     *
     * (func_0013CFA8, loop 0x13D648 -> 0x13D040). Reporting a change on every
     * call made that loop infinite: the main thread pegged one core inside
     * libpad and the title never got past its first rendered screen.
     *
     * So hand out one packet per host report and report len = 0 for any read
     * after that until the next one arrives (pad_poll_backend sets the flag when
     * it actually re-polls, every PAD_POLL_INTERVAL_MS). That is what the
     * hardware does: a pad streams reports at a fixed rate whether or not
     * anything changed, and libpad buffers them.
     *
     * Reporting only on CHANGE instead is wrong and was tried: a HELD button
     * produces exactly one packet, so a title that reads button[] only when
     * len > 0 sees the press for a single frame and then sees nothing. In this
     * game that came out as jump being the only control that seemed to work and
     * attack firing once.
     *
     * PAD_ALWAYS_CHANGE=1 restores the old always-a-packet behaviour. */
    {
        static int always = -1;
        if (always < 0) always = getenv("PAD_ALWAYS_CHANGE") ? 1 : 0;
        if (!always && port_no < PAD_MAX_HOST_PORTS && data->len) {
            if (!s_data_fresh[port_no]) data->len = 0;   /* nothing new: end the drain */
            else                        s_data_fresh[port_no] = 0;
        }
        if (port_no == 0 && data->len) s_pad0_deliv++;   /* PORT_KBM_WHEEL: a report the game took */
    }
    {
        unsigned int ea = (unsigned int)(uintptr_t)data_guest;
        vm_write32((unsigned long long)ea + 0, (unsigned int)data->len);   /* len (s32) */
        for (int _i = 0; _i < CELL_PAD_MAX_CODES; _i++)                    /* button[] u16 */
            vm_write16((unsigned long long)ea + 4 + (unsigned int)_i * 2, data->button[_i]);
    }
    return CELL_OK;
}

/* cellPadGetInfo (v1 API, NID 0x3AAAD464) — used by PSL1GHT's ioPadGetInfo.
 * Layout (RPCS3 cellPad.h CellPadInfo, all big-endian):
 *   +0x00 u32 max_connect        +0x04 u32 now_connect   +0x08 u32 system_info
 *   +0x0C u16 vendor_id[127]     +0x10A u16 product_id[127] +0x208 u8 status[127]
 *   (CELL_MAX_PADS / PSL1GHT MAX_PADS = 127 -- NOT 7; see below)
 * Leaving this unimplemented let the guest read stack garbage as pad state and
 * run off into the weeds before ever reaching gcm init. */
s32 cellPadGetInfo(CellPadInfo2* info)
{
    uint32_t gaddr = (uint32_t)(uintptr_t)info;
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;
    if (!gaddr)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    pad_poll_backend();

    /* Present a virtual pad on port 0 when nothing physical is attached, the
     * same as cellPadGetInfo2 does.
     *
     * The two entry points disagreed: GetInfo2 carried the fallback and GetInfo
     * did not, so which one a title imports decided whether it believed a
     * controller existed. The Orange Box's chooser imports GetInfo (v1) and
     * never GetInfo2, so it saw zero pads, opened "SIXAXIS wireless controller
     * not detected", took the auto-OK, and opened it again -- forever, before
     * it ever finished booting. Both entry points describe the same hardware
     * and have to answer the same way. */
    u32 connected = 0;
    for (u32 i = 0; i < s_max_connect && i < PAD_MAX_HOST_PORTS; i++)
        if (s_host_state[i].connected || i == 0) connected++;

    vm_write32(gaddr + 0x00, s_max_connect);
    vm_write32(gaddr + 0x04, connected);
    vm_write32(gaddr + 0x08, 0);                       /* system_info */
    /* CellPadInfo (v1) sizes its arrays by CELL_MAX_PADS = 127, not by the 7
     * ports: vendor_id[127] @0x0C, product_id[127] @0x10A, status[127] @0x208.
     * Packed for 7 ports, status landed at 0x28 and GH3 -- which reads
     * info+0x208+port -- saw port 0 disconnected and never polled the pad. */
    for (u32 i = 0; i < CELL_PAD_MAX_PORT_NUM; i++) {
        int on = (i < s_max_connect && i < PAD_MAX_HOST_PORTS &&
                  (s_host_state[i].connected || i == 0));
        vm_write16(gaddr + 0x00C + i * 2, on ? 0x054C : 0);   /* vendor: Sony  */
        vm_write16(gaddr + 0x10A + i * 2, on ? 0x0268 : 0);   /* product: DS3  */
        vm_write8(gaddr + 0x208 + i, on ? CELL_PAD_STATUS_CONNECTED : 0);
    }
    return CELL_OK;
}

s32 cellPadGetInfo2(CellPadInfo2* info_guest)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    if (!info_guest)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    /* Poll to get latest connection state */
    pad_poll_backend();

    /* Build in a local host struct, then copy to guest memory big-endian. */
    CellPadInfo2 _in; CellPadInfo2* info = &_in;
    memset(info, 0, sizeof(CellPadInfo2));
    info->max_connect = s_max_connect;

    u32 connected = 0;
    for (u32 i = 0; i < s_max_connect && i < PAD_MAX_HOST_PORTS; i++) {
        /* Always present a virtual pad on port 0 (standard emulator behavior) so
         * boot flows that block until a controller is connected can proceed even
         * with no physical device attached. */
        if (s_host_state[i].connected || i == 0) {
            info->port_status[i]       = CELL_PAD_STATUS_CONNECTED;
            info->port_setting[i]      = s_port_setting[i];
            info->device_capability[i] = CELL_PAD_CAPABILITY_PS3_CONFORMITY
                                       | CELL_PAD_CAPABILITY_PRESS_MODE
                                       | CELL_PAD_CAPABILITY_SENSOR_MODE
                                       | CELL_PAD_CAPABILITY_HP_ANALOG_STICK
                                       | CELL_PAD_CAPABILITY_ACTUATOR;
            info->device_type[i]       = CELL_PAD_DEV_TYPE_STANDARD;
            connected++;
        } else {
            info->port_status[i] = CELL_PAD_STATUS_DISCONNECTED;
        }
    }
    info->now_connect = connected;

    /* copy to guest big-endian (CellPadInfo2 is all u32 fields) */
    {
        unsigned int ea = (unsigned int)(uintptr_t)info_guest;
        for (unsigned int _o = 0; _o < sizeof(CellPadInfo2); _o += 4)
            vm_write32((unsigned long long)ea + _o, *(u32*)((char*)info + _o));
    }
    return CELL_OK;
}

/* cellPadPeriphGetInfo -- the peripheral-class view of the pad ports (NID
 * 0x4CC9B68D). LBP polls this during boot; leaving it unresolved returned
 * CELL_OK with the caller's CellPadPeriphInfo left as uninitialised stack
 * garbage, so the game read junk port_status/pclass_type for all 7 ports.
 *
 * Layout (SDK cell/pad/pad_codes.h) -- all u32, so the whole struct marshals
 * big-endian in one sweep like cellPadGetInfo2:
 *   max_connect, now_connect, system_info,
 *   port_status[7], port_setting[7], device_capability[7],
 *   device_type[7], pclass_type[7], pclass_profile[7]
 * We report a standard DUALSHOCK-class pad (pclass_type STANDARD = 0, no
 * profile bits) mirroring the ports cellPadGetInfo2 already reports. */
s32 cellPadPeriphGetInfo(CellPadPeriphInfo* info_guest)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;
    if (!info_guest)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    pad_poll_backend();

    CellPadPeriphInfo _in; CellPadPeriphInfo* info = &_in;
    memset(info, 0, sizeof(CellPadPeriphInfo));
    info->max_connect = s_max_connect;
    info->system_info = 0;

    u32 connected = 0;
    for (u32 i = 0; i < s_max_connect && i < CELL_PAD_MAX_PORT_NUM; i++) {
        /* Same virtual-pad-on-port-0 rule as cellPadGetInfo2, so both views of
         * the ports agree (a game that cross-checks them must see one truth). */
        if ((i < PAD_MAX_HOST_PORTS && s_host_state[i].connected) || i == 0) {
            info->port_status[i]       = CELL_PAD_STATUS_CONNECTED;
            info->port_setting[i]      = s_port_setting[i];
            info->device_capability[i] = CELL_PAD_CAPABILITY_PS3_CONFORMITY
                                       | CELL_PAD_CAPABILITY_PRESS_MODE
                                       | CELL_PAD_CAPABILITY_SENSOR_MODE
                                       | CELL_PAD_CAPABILITY_HP_ANALOG_STICK
                                       | CELL_PAD_CAPABILITY_ACTUATOR;
            info->device_type[i]       = CELL_PAD_DEV_TYPE_STANDARD;
            info->pclass_type[i]       = CELL_PAD_PCLASS_TYPE_STANDARD;
            info->pclass_profile[i]    = 0;
            connected++;
        } else {
            info->port_status[i] = CELL_PAD_STATUS_DISCONNECTED;
        }
    }
    info->now_connect = connected;

    { unsigned int ea = (unsigned int)(uintptr_t)info_guest;
      for (unsigned int _o = 0; _o < sizeof(CellPadPeriphInfo); _o += 4)
          vm_write32((unsigned long long)ea + _o, *(u32*)((char*)info + _o)); }

    { static int _n = 0;
      if (PS3_LOG_FIRST(_n, 2))
          printf("[cellPad] PeriphGetInfo(max=%u now=%u) -> STANDARD class\n",
                 info->max_connect, connected); }
    return CELL_OK;
}

s32 cellPadSetPortSetting(u32 port_no, u32 port_setting)
{
    printf("[cellPad] SetPortSetting(port=%u, setting=0x%X)\n",
           port_no, port_setting);

    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    if (port_no >= CELL_PAD_MAX_PORT_NUM)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    s_port_setting[port_no] = port_setting;
    return CELL_OK;
}

/* cellPadInfoPressMode (NID 0x0E2DFAAD) / cellPadSetPressMode (NID 0xF83F8182)
 *
 * Press mode makes the digital buttons report an analog 0..255 pressure in the
 * extended part of CellPadData. A DS3 supports it, and the virtual pad reported
 * by cellPadGetInfo/GetInfo2 already advertises CELL_PAD_CAPABILITY_PRESS_MODE,
 * so these have to agree with that claim rather than fall through to the
 * unresolved-NID path.
 *
 * Info returns 1 when the port supports press mode; Set toggles it, recorded in
 * the same s_port_setting word cellPadSetPortSetting uses so a title that reads
 * the setting back sees what it asked for. */
s32 cellPadInfoPressMode(u32 port_no)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;
    if (port_no >= CELL_PAD_MAX_PORT_NUM)
        return CELL_PAD_ERROR_INVALID_PARAMETER;
    return 1;                                  /* supported */
}

s32 cellPadSetPressMode(u32 port_no, u32 mode)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;
    if (port_no >= CELL_PAD_MAX_PORT_NUM)
        return CELL_PAD_ERROR_INVALID_PARAMETER;
    if (mode)
        s_port_setting[port_no] |= CELL_PAD_SETTING_PRESS_ON;
    else
        s_port_setting[port_no] &= ~(u32)CELL_PAD_SETTING_PRESS_ON;
    return CELL_OK;
}

s32 cellPadGetCapabilityInfo(u32 port_no, CellPadCapabilityInfo* info)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    if (port_no >= CELL_PAD_MAX_PORT_NUM || !info)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    u32 info_ea = (u32)(uintptr_t)info;
    for (u32 i = 0; i < CELL_PAD_MAX_CODES; i++)
        vm_write32(info_ea + i * 4, 0);

    /* Report standard DualShock 3 capabilities */
    vm_write32(info_ea, CELL_PAD_CAPABILITY_PS3_CONFORMITY
                        | CELL_PAD_CAPABILITY_PRESS_MODE
                        | CELL_PAD_CAPABILITY_SENSOR_MODE
                        | CELL_PAD_CAPABILITY_HP_ANALOG_STICK
                        | CELL_PAD_CAPABILITY_ACTUATOR);

    return CELL_OK;
}

s32 cellPadSetActDirect(u32 port_no, CellPadActParam* param)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    if (port_no >= CELL_PAD_MAX_PORT_NUM || !param)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    param = GUEST_PTR(param, CellPadActParam*);

    if (port_no >= PAD_MAX_HOST_PORTS)
        return CELL_OK;

    u16 lo, hi;
    pad_rumble_levels(param->motor[CELL_PAD_ACTUATOR_PARAM_SMALL],
                      param->motor[CELL_PAD_ACTUATOR_PARAM_LARGE], &lo, &hi);
    s_rumble[port_no].lo = lo;
    s_rumble[port_no].hi = hi;

#if PAD_BACKEND_XINPUT
    /* XInput keeps the motors at what they were last set to: no renewal. */
    if (s_host_state[port_no].connected) {
#if PAD_HAVE_SDL3
        /* SDL3: the input thread renews it (DualSense / DualShock 4 included) */
        if (s_backend == 1) { if (s_port_slot[port_no] >= 0) padx_set_rumble(s_port_slot[port_no], lo, hi); } else
#endif
        { XINPUT_VIBRATION vib;
        vib.wLeftMotorSpeed  = (WORD)lo;
        vib.wRightMotorSpeed = (WORD)hi;
        XInputSetState((DWORD)port_no, &vib); }
    }
#endif

#if PAD_BACKEND_SDL2
    pad_sdl_rumble_send((int)port_no);
#endif

    return CELL_OK;
}

s32 cellPadClearBuf(u32 port_no)
{
    if (!s_pad_initialized)
        return CELL_PAD_ERROR_NOT_OPENED;

    if (port_no >= CELL_PAD_MAX_PORT_NUM)
        return CELL_PAD_ERROR_INVALID_PARAMETER;

    /* Nothing to clear in our implementation -- state is polled fresh */
    return CELL_OK;
}
