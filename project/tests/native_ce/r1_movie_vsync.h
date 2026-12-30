/* C5: OLD RFOM_MOVIE_VSYNC (rsx_d3d12_backend.c present_blit 3440-3500, rfom_movie_pace.h) for the CE
 * Vulkan present.
 *
 * R1 runs with v-sync off (RSX_VSYNC=0, launcher default), so the swap chain presents IMMEDIATE. A
 * 30 fps movie (flip mode 2 and the video decoder fed in the last 500 ms) presented that way tears
 * every frame and judders on a fixed-refresh panel. OLD's rule: on a refresh rate that shows 30 fps
 * evenly (60/120/240/300/360/480 Hz, the frame clock locks to the real vblank there, main.cpp
 * RFOM_MOVIE_VBLANK_LOCK), an unknown rate, or without tearing presents, movies present with v-sync;
 * any other rate (144, 165 Hz...) with tearing presents is left to VRR like gameplay.
 * RFOM_MOVIE_VSYNC=N (1-4) forces v-sync, 0 / empty / negative = never (the old present), RFOM_FPS=vrr
 * = 0 as well; RFOM_DISPLAY_SYNC=fixed forces v-sync unless RFOM_MOVIE_VSYNC is set.
 *
 * Vulkan fixes the present mode per swap chain, so the chain is rebuilt as FIFO when a movie starts
 * and back when it ends (one rebuild each way; v-sync intervals 2-4 become FIFO, interval 1). */
#ifndef R1_MOVIE_VSYNC_H
#define R1_MOVIE_VSYNC_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../rfom_movie_pace.h"

/* RFOM_MOVIE_VSYNC / RFOM_FPS as OLD read them: -1 = by display (auto), 0 = off, 1-4 = forced. */
static int r1_movie_mv_parse(const char* mv_env, const char* fps, int* explicit_set)
{
    *explicit_set = mv_env != NULL;
    if (mv_env) {
        int mv = atoi(mv_env);
        if (mv < 0) mv = 0;
        return mv > 4 ? 4 : mv;
    }
    return (fps && rfom_pace_ieq(fps, "vrr")) ? 0 : -1;
}

/* RFOM_DISPLAY_SYNC fixed ("fixed", "vsync", "on", "1"; port_display_sync.h pds_parse_mode). */
static int r1_movie_fixed_parse(const char* e)
{
    if (!e) return 0;
    return rfom_pace_ieq(e, "fixed") || rfom_pace_ieq(e, "vsync") || rfom_pace_ieq(e, "on") || !strcmp(e, "1");
}

/* OLD's movie interval: 0 = present as set (no v-sync), N = v-sync interval N. per_us = the display's
 * refresh period (0 unknown), tearing = tearing presents available. */
static int r1_movie_interval(int mv, int mv_explicit, int fixed, double per_us, int tearing)
{
    const int fx = fixed && (mv < 0 || (mv == 0 && !mv_explicit));
    const int iv = fx ? 1 : mv < 0 ? rfom_movie_vsync_default(per_us, tearing) : mv;
    return (mv || fx) ? iv : 0;
}

/* Tearing presents as OLD present_notear saw them: RFOM_PRESENT=notear / mailbox / fifo = none. */
static int r1_movie_notear(const char* e)
{
    return e && (rfom_pace_ieq(e, "notear") || rfom_pace_ieq(e, "mailbox") || rfom_pace_ieq(e, "fifo"));
}

typedef struct {
    int init, mv, mv_env, fixed, notear, said, said_n;
    double per_us;
    unsigned long long last_q;
} r1_movie_vsync_state;

/* One present. movie = flip mode 2 and the decoder fed in the last 500 ms; imm_ok = the surface
 * offers IMMEDIATE (tearing presents). Returns 1 = present this frame with v-sync (FIFO). */
static int r1_movie_vsync_step(r1_movie_vsync_state* s, unsigned long long now_ms, int vsync, int movie,
                               int imm_ok, double (*period_us)(void))
{
    if (!s->init) {
        s->init = 1; s->said = -1;
        s->mv = r1_movie_mv_parse(getenv("RFOM_MOVIE_VSYNC"), getenv("RFOM_FPS"), &s->mv_env);
        s->fixed = r1_movie_fixed_parse(getenv("RFOM_DISPLAY_SYNC"));
        s->notear = r1_movie_notear(getenv("RFOM_PRESENT"));
    }
    if (vsync || !movie) return 0;
    if (!s->last_q || now_ms - s->last_q >= 500) {   /* the display's refresh rate (window moved) */
        s->last_q = now_ms ? now_ms : 1;
        s->per_us = period_us ? period_us() : 0.0;
    }
    const double per_us = s->per_us;
    const int fx = s->fixed && (s->mv < 0 || (s->mv == 0 && !s->mv_env));
    const int iv = r1_movie_interval(s->mv, s->mv_env, s->fixed, per_us, imm_ok && !s->notear);
    if ((s->mv || fx) && iv != s->said && s->said_n < 16) {
        s->said = iv; s->said_n++;
        if (fx)
            fprintf(stderr, "[rsx engine/vulkan] movie: vsync present (RFOM_DISPLAY_SYNC=fixed, display %.2f Hz)\n",
                    per_us > 0.0 ? 1e6 / per_us : 0.0);
        else if (s->mv > 0)
            fprintf(stderr, "[rsx engine/vulkan] movie: vsync present (RFOM_MOVIE_VSYNC=%d%s)\n", s->mv,
                    s->mv > 1 ? "; Vulkan FIFO shows every refresh, interval 1" : "");
        else if (iv)
            fprintf(stderr, "[rsx engine/vulkan] movie: vsync present (display %.2f Hz, %s; RFOM_MOVIE_VSYNC=0 = no vsync)\n",
                    per_us > 0.0 ? 1e6 / per_us : 0.0,
                    !(per_us > 0.0) ? "refresh rate unknown"
                    : rfom_movie_lock_k(per_us) ? "shows 30 fps evenly" : "no tearing/VRR presents");
        else
            fprintf(stderr, "[rsx engine/vulkan] movie: no vsync, tearing allowed (VRR) -- display %.2f Hz can't show "
                            "30 fps evenly; if your screen has no VRR and videos tear, set RFOM_MOVIE_VSYNC=1\n",
                    1e6 / per_us);
    }
    return iv > 0;
}

#ifndef R1_MOVIE_VSYNC_NO_HOST
#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>
/* DwmGetCompositionTimingInfo through GetProcAddress: no dwmapi.lib on the link line. */
static double r1_movie_display_period_us(void)
{
    typedef HRESULT (WINAPI *fn_t)(HWND, DWM_TIMING_INFO*);
    static fn_t fn; static int tried;
    if (!tried) { tried = 1; HMODULE m = LoadLibraryA("dwmapi.dll"); if (m) fn = (fn_t)(void*)GetProcAddress(m, "DwmGetCompositionTimingInfo"); }
    if (!fn) return 0.0;
    DWM_TIMING_INFO ti; memset(&ti, 0, sizeof ti); ti.cbSize = sizeof ti;
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
    return (SUCCEEDED(fn(NULL, &ti)) && ti.qpcRefreshPeriod && qf.QuadPart)
         ? (double)ti.qpcRefreshPeriod * 1e6 / (double)qf.QuadPart : 0.0;
}
static unsigned long long r1_movie_now_ms(void) { return GetTickCount64(); }
#else
static double r1_movie_display_period_us(void) { return 0.0; }
static unsigned long long r1_movie_now_ms(void) { return 1; }
#endif
extern unsigned int cellGcm_get_flip_mode(void);   /* cellGcmSys.c */
extern int cellVdec_movie_active(unsigned window_ms);   /* cellVdec.c (ps3recomp_runtime) */
static int r1_movie_on_screen(void) { return cellGcm_get_flip_mode() == 2 && cellVdec_movie_active(500); }
#endif
#endif
