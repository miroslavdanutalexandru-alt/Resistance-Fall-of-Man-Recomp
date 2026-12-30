/* V23: OLD R1 RSX_START_BACKGROUND (rsx_d3d12_backend.c 2200-2203): '1' = open behind the others without focus,
 * '2' = also off screen / off the taskbar; the first character decides. CE's Vulkan window took only the exact
 * string "1" (created hidden), so OLD's "2" (unattended benchmark runs) opened a visible, focused window.
 * Both now start hidden and unfocused on CE (stricter than OLD's '1', which test runs rely on). */
#ifndef R1_START_BG_H
#define R1_START_BG_H
static int r1_start_bg(const char* e)
{
    return e && (e[0] == '1' || e[0] == '2');
}
#endif
