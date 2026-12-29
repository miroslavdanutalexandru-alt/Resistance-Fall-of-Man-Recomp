#include "ce_mouse_bridge.h"
#ifdef _WIN32
#include <windows.h>
#include "../../r1_mouse_buttons.h"
#endif

static int request, held, x, y, wheel;
void rsx_host_mouse_capture(int on) { request = on; }
int rsx_host_mouse_captured(void) { return held; }
void rsx_host_mouse_take_motion(int* dx, int* dy)
{
    *dx = x; *dy = y;
    x = y = 0;
}
int rsx_host_mouse_take_wheel(void)
{
    int result = wheel;
    wheel = 0;
    return result;
}

int main(void)
{
    x = 10;
    CeMouseFrame f = ce_mouse_poll(1, 1);
    if (!request || f.held || f.dx) return 1;
#ifdef _WIN32
    const KbmBind binds[] = {
        { VK_RBUTTON, KA_BTN, 4 }, { VK_MBUTTON, KA_WEAPON, 1 },
        { VK_MBUTTON, KA_BTN, 8 }, { VK_MBUTTON, KA_BTN, 16 }
    };
    if (kbm_button_allowed(VK_RBUTTON, f.held) || !kbm_button_allowed('W', f.held) ||
        kbm_reaper_buttons(binds, 4, 1, f.held, 1000, 999, 0)) return 6;
#endif
    held = 1;
    x = -300; y = 257; wheel = -2;
    f = ce_mouse_poll(1, 1);
    if (!f.held || f.dx != -300 || f.dy != 257 || f.wheel != -2) return 2;
#ifdef _WIN32
    if (!kbm_button_allowed(VK_RBUTTON, f.held) ||
        kbm_reaper_buttons(binds, 4, 1, f.held, 1000, 751, 800) != 24) return 7;
    if (kbm_reaper_buttons(binds, 4, 0, f.held, 1000, 999, 0) ||
        kbm_reaper_buttons(binds, 4, 1, f.held, 1000, 750, 0) ||
        kbm_reaper_buttons(binds, 4, 1, f.held, 1000, 999, 801) ||
        kbm_reaper_buttons(binds, 2, 1, f.held, 1000, 999, 0)) return 8;
#endif
    f = ce_mouse_poll(1, 1);
    if (f.dx || f.dy || f.wheel) return 3;
    for (int focus = 0; focus <= 1; ++focus) {
        x = 32; y = -17; wheel = 1;
        f = ce_mouse_poll(focus, !focus);
        if (request || f.held || f.dx || f.dy || f.wheel) return 4;
        f = ce_mouse_poll(1, 1);
        if (!request || f.dx || f.dy || f.wheel) return 5;
    }
    return 0;
}
