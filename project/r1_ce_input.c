#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include "cellPad.h"
#include "cellMouse.h"
#include "pad_host_state.h"
#include "tests/native_ce/ce_mouse_bridge.h"
#include "../ps3recomp/include/ps3emu/port_pc_extras.h"
#include "../ps3recomp/libs/input/kbm_stick.h"
#include "../ps3recomp/libs/input/kbm_drive.h"
#include "../ps3recomp/libs/input/pad_squircle.h"

volatile unsigned long long g_port_play_ms, g_pad_inj_until;
volatile u32 g_pad_inj_btn, g_pad_inj_clear, g_pad_inj_sticks = 0x80808080u;
static PadHostState s_host_state[1];
static volatile unsigned s_pad0_deliv;
#define R1_CE_BINDINGS
#include "r1_controls.inc"
#include "rfom_aspect.h"
#include "rsx_draw_engine.h"
#include "r1_ce_title.h"

void r1_install_providers(void)
{
    /* The level host owns the single CE stand-in slot. */
    r1_ce_install_providers(1);
}

extern volatile float g_rsx_aspect_mul;
extern volatile unsigned long long g_rsx_aspect_ms;
extern u32 cellGcm_get_flip_mode(void);

static unsigned aspect_setting(const char* key, int fallback)
{
    const char* value = getenv(key);
    const int n = value && *value ? atoi(value) : fallback;
    return n > 0 ? (unsigned)n : 0;
}

static unsigned scene_min, hold, scene_hold, rearm, pause_press;
#ifdef R1_CE_YORK_RDOC
#include <renderdoc_app.h>
static void york_capture(void)
{
    static int captured;
    if (captured ||
        GetFileAttributesA("logs\\capture-peak.req") == INVALID_FILE_ATTRIBUTES) return;
    HMODULE module = GetModuleHandleA("renderdoc.dll");
    if (!module) return;
    pRENDERDOC_GetAPI get_api = (pRENDERDOC_GetAPI)GetProcAddress(module, "RENDERDOC_GetAPI");
    RENDERDOC_API_1_0_0* api = NULL;
    if (get_api && get_api(eRENDERDOC_API_Version_1_0_0, (void**)&api)) {
        captured = 1;
        fprintf(stderr, "[york] requesting frame capture\n");
        api->TriggerCapture();
    }
}
#endif
static float r1_stretch(u32 depth_draws)
{
#ifdef R1_CE_YORK_RDOC
    york_capture();
#endif
    static unsigned long long scene, run_start, held;
    const unsigned long long now = GetTickCount64();
    if (scene_min && depth_draws >= scene_min)
        rfom_aspect_scene_stamp(&scene, &run_start, now);
    const unsigned long long play = g_rfom_play_ms, press = g_rfom_menu_press_ms;
    const int paused = pause_press && press && play && play < press + 150 && now >= play + 50;
    const float mul = rearm && (paused || g_rfom_pause_ui) ? 1.0f :
        rfom_aspect_present_mul(g_rsx_aspect_mul, g_rsx_aspect_ms, scene, now,
                                hold, scene_hold, cellGcm_get_flip_mode() == 2);
    return rfom_aspect_gate(&held, mul, play, scene, run_start, now, rearm);
}

void r1_install_aspect(void)
{
    scene_min = aspect_setting("RFOM_ASPECT_SCENE_DRAWS", 32);
    hold = aspect_setting("RFOM_ASPECT_HOLD", 2000);
    scene_hold = scene_min ? aspect_setting("RFOM_ASPECT_SCENE_HOLD", 500) : 0;
    rearm = scene_min && aspect_setting("RFOM_MENU_ASPECT", 1) ?
        aspect_setting("RFOM_ASPECT_REARM_MS", 1000) : 0;
    pause_press = aspect_setting("RFOM_PAUSE_PRESS_ASPECT", 1);
    rsx_present_set_stretch(r1_stretch);
}

static int gyro_mode, gyro_invert, sixaxis, swap_labels;
static double gyro_sens = 2.0;
static int glyph = -1;

void cellpad_set_glyph_pref(const char* v)
{
    if (!v) v = "";
    glyph = !_stricmp(v, "xbox") ? 1 :
            (!_stricmp(v, "ps") || !_stricmp(v, "playstation")) ? 2 :
            (!_stricmp(v, "nintendo") || !_stricmp(v, "switch")) ? 3 :
            (!_stricmp(v, "keys") || !_stricmp(v, "keyboard")) ? 0 : -1;
}

/* the PC menu (r1_ce_pcmenu.inc): live mouse sensitivity, as OLD cellPad.c */
double cellpad_mouse_sens(void) { return s_kbm_sens; }
void cellpad_set_mouse_sens(double s)
{
    if (!(s >= 0.1)) s = 0.1;
    if (s > 4.0) s = 4.0;
    s_kbm_sens = s;
    g_ml_deg_per_count = s_ml_deg * s_kbm_sens;
}

static void update_device(void)
{
    int kind = cellPad_host_kind(0);
    g_rfom_input_kbm = kind == CELL_PAD_HOST_NONE;
    int dev = glyph >= 0 ? glyph : g_rfom_input_kbm ? 0 :
              kind == CELL_PAD_HOST_SWITCH ? 3 :
              kind >= CELL_PAD_HOST_PS3 && kind <= CELL_PAD_HOST_PS5 ? 2 : 1;
    if (dev != g_rfom_prompt_dev) {
        g_rfom_prompt_dev = dev;
        InterlockedIncrement(&g_rfom_prompt_gen);
    }
}

int cellpad_nintendo_swap(void) { return swap_labels; }

void cellpad_set_pad_opt(const char* key, const char* v)
{
    if (!v) v = "";
    if (!_stricmp(key, "gyro"))
        gyro_mode = !_stricmp(v, "aim") || !strcmp(v, "2") ? 2 : !_stricmp(v, "on") || !strcmp(v, "1");
    else if (!_stricmp(key, "gyrosens")) {
        double s = atof(v);
        gyro_sens = s >= 0.05 && s <= 20 ? s : 2.0;
    } else if (!_stricmp(key, "gyroinvy")) gyro_invert = atoi(v) != 0;
    else if (!_stricmp(key, "nswap")) swap_labels = atoi(v) != 0;
    else if (!_stricmp(key, "PAD_SIXAXIS")) sixaxis = atoi(v) != 0;
    else if (!_stricmp(key, "PAD_CROUCH_MODE")) s_pad_crouch_mode = pcx_btn_mode(v);
    else if (!_stricmp(key, "PAD_BACKGROUND_INPUT")) s_pad_bg_mode = pcx_bg_mode(v);
    else if (!_stricmp(key, "background") || !_stricmp(key, "focus")) s_pad_bg_run = pcx_bg_keeps_running(v);
    cellPad_enable_host_motion(sixaxis || gyro_mode);
}

int cellpad_gyro_take(double* yaw, double* pitch)
{
    static ULONGLONG previous;
    const ULONGLONG now = GetTickCount64(), dt = now - previous;
    previous = now;
    *yaw = *pitch = 0;
    float accel[3], rate[3];
    if (!gyro_mode || dt > 150 || g_rfom_input_block || g_rfom_input_kbm ||
        !pad_bg_input_ok() || (gyro_mode == 2 && !rfom_is_zoomed()) ||
        !cellPad_host_motion(0, accel, rate)) return 0;
    const double scale = gyro_sens * dt * (180.0 / 3.141592653589793 / 1000.0);
    *yaw = -rate[1] * scale;
    *pitch = rate[0] * scale * (gyro_invert ? -1 : 1);
    return 1;
}

#include "r1_input_callbacks.inc"
