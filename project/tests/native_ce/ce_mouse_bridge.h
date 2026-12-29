#pragma once
#include "rsx_host_mouse.h"

typedef struct CeMouseFrame {
    int held, dx, dy, wheel;
} CeMouseFrame;

static inline CeMouseFrame ce_mouse_poll(int focused, int want_capture)
{
    CeMouseFrame frame = {0};
    const int request = focused && want_capture;
    rsx_host_mouse_capture(request);
    frame.held = request && rsx_host_mouse_captured();
    /* Drain on release as well: capture changes are posted to the window thread. */
    rsx_host_mouse_take_motion(&frame.dx, &frame.dy);
    frame.wheel = rsx_host_mouse_take_wheel();
    if (!frame.held) frame.dx = frame.dy = frame.wheel = 0;
    return frame;
}
