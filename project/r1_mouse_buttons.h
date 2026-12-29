#pragma once
#include <stdint.h>

enum { KA_NONE = 0, KA_BTN, KA_LS_UP, KA_LS_DOWN, KA_LS_LEFT, KA_LS_RIGHT,
       KA_RS_UP, KA_RS_DOWN, KA_RS_LEFT, KA_RS_RIGHT, KA_INTERACT, KA_WEAPON };
typedef struct { int vk; int act; uint16_t btn; } KbmBind;

static inline int kbm_button_allowed(int vk, int captured)
{
    return captured || (vk != VK_LBUTTON && vk != VK_RBUTTON && vk != VK_MBUTTON &&
                        vk != VK_XBUTTON1 && vk != VK_XBUTTON2);
}

static inline uint16_t kbm_reaper_buttons(const KbmBind* bindings, int count,
                                         int enabled, int captured, uint64_t now,
                                         uint64_t seen, uint64_t driving)
{
    if (!enabled || !captured || !seen || now - seen >= 250 ||
        (driving && now - driving < 200)) return 0;
    uint16_t buttons = 0;
    for (int i = 0; i < count; ++i)
        if (bindings[i].vk == VK_MBUTTON && bindings[i].act == KA_BTN)
            buttons |= bindings[i].btn;
    return buttons;
}
