#pragma once
extern "C" int r1_ce_video_next_guest(void);
extern "C" void rsx_vulkan_engine_shutdown(void);

namespace r1_handover {
// Exercise real WSI lifetime without running either guest or touching saves.
inline int video_fixture() {
    if (_putenv_s("RSX_START_BACKGROUND", "1") || _putenv_s("RSX_DISPLAY", "windowed") ||
        _putenv_s("PS3RECOMP_VULKAN_HEADLESS", "0") || _putenv_s("PS3RECOMP_PSO_WAIT", "1"))
        return failure;
    if (rsx_vulkan_engine_init(1280, 720, "R1 video lifecycle")) return failure;
    const bool ok = !r1_ce_video_next_guest() && !r1_ce_video_next_guest();
    rsx_vulkan_engine_shutdown();
    return ok ? 0 : failure;
}
}
