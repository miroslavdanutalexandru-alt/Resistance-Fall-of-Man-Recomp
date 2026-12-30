/* C8: OLD RFOM_DISPLAY_SYNC fixed-refresh pacing (rsx_d3d12_backend.c pacing_apply 3304-3433, present_blit
 * 3465-3510, 3625-3626; project/port_display_sync.h, the same copy) for the CE Vulkan present.
 *
 * auto (default): a background thread measures whether VRR (G-Sync / FreeSync) follows the presents
 * ("[display] VRR effective: yes/no"). Until it has decided, presents use v-sync (FIFO; R1 plays with
 * RSX_VSYNC=0, so IMMEDIATE tore on a fixed refresh, issue #43). On a fixed refresh the frame limit
 * (project/stubs.cpp rfom_fps_pacing_set) becomes refresh / k with FIFO presents, so every frame stays
 * on screen for k refreshes (issues #38, #41, #42). fixed = always; vrr = never (still measured); off = no
 * measuring (RFOM_DISPLAY_SYNC, else PORT_DISPLAY_SYNC). PORT_PACING_ADAPT=0: never steps slower.
 *
 * Vulkan has no sync interval: FIFO is OLD's interval 1, so every plan with k >= 2 takes OLD's
 * "past interval 4" branch (interval 1, the limiter at the exact rate, phase-locked to the vblanks by
 * rfom_pacing_correction_ms), as the R2/R3 Vulkan ports do. RFOM_FPS=orig: gameplay untouched; the front
 * end (no port limiter) and movies on a fixed refresh: FIFO. */
#ifndef R1_DISPLAY_SYNC_H
#define R1_DISPLAY_SYNC_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef R1_PDS_NO_HOST
#define PDS_LOGIC_ONLY
#endif
#include "../../port_display_sync.h"

typedef struct {
    int fixed, provisional;   /* pds_fixed(), pds_provisional() */
    double hz;                /* pds_hz() */
    long gen;                 /* pds_gen() */
    double target;            /* rfom_fps_target(): the frame-rate setting, < 0 = RFOM_FPS=orig */
    int live;                 /* rfom_pacing_limiter_live(): the port's frame limiter runs */
    int hold;                 /* rfom_pacing_hold(): a scripted 30 fps sequence */
    double now_ms;            /* this present (ms) */
    int mv, mv_env;           /* RFOM_MOVIE_VSYNC as r1_movie_mv_parse reads it */
} r1_pds_in;

typedef struct {
    int init, cur, cmult, nlog, ad_log, said_orig, said_fe, pll, movie;
    long cgen;
    pds_plan cp;
    pds_adapt ad;
} r1_pds_state;

/* One present. movie = OLD's (v-sync off, flip mode 2, the decoder fed in the last 500 ms).
 * Returns 1 = this present needs v-sync (a FIFO chain) although RSX_VSYNC is off (0 with RSX_VSYNC on:
 * the chain is FIFO anyway). *pace = the frame limit to set (fps, 0 = back to RFOM_FPS), or -1 = unchanged. */
static int r1_pds_apply(r1_pds_state* s, const r1_pds_in* in, int vsync, int movie, double* pace)
{
    *pace = -1.0;
    if (!s->init) {
        s->init = 1; s->cgen = -1;
        pds_adapt_init(&s->ad, pds_parse_adapt(getenv("PORT_PACING_ADAPT")));
    }
    s->movie = movie;
    if (movie)   /* the movie path: v-sync on a fixed refresh unless RFOM_MOVIE_VSYNC says otherwise; the plan stays */
        return !vsync && in->fixed && (in->mv < 0 || (in->mv == 0 && !in->mv_env));
    int vs = vsync;
    if (!in->fixed) {
        if (s->cur) {
            s->cur = 0; s->pll = 0; *pace = 0.0;
            pds_adapt_reset(&s->ad);
            fprintf(stderr, "[display] fixed-refresh pacing off: frame limit back to RFOM_FPS, presents as set (RSX_VSYNC)\n");
        }
        if (in->provisional && vs == 0) vs = 1;   /* auto, not measured yet: v-sync, no tearing (issue #43) */
        return !vsync && vs;
    }
    if (in->target < 0.0) {
        if (!s->said_orig++) fprintf(stderr, "[display] fixed-refresh pacing: not with RFOM_FPS=orig (the game's own 30 fps pacing); movies only\n");
        return 0;
    }
    if (!in->live) {
        pds_adapt_restart(&s->ad);
        if (!s->said_fe++) fprintf(stderr, "[display] fixed-refresh pacing: waits for the port's frame limiter (not running: front end / loading) -- vsync every refresh until then\n");
        return !vsync;
    }
    const int mult = 1;   /* no frame generation on CE */
    const double hz = in->hz;
    if (!(hz > 1.0)) return 0;
    const double maxr = pds_max_real(in->target);
    if (s->cur && mult != s->cmult) pds_adapt_reset(&s->ad);
    int adapted = 0;
    if (s->cur && mult == s->cmult && s->cp.k >= 1 && in->hold) pds_adapt_restart(&s->ad);
    else if (s->cur && mult == s->cmult && s->cp.k >= 1)
        adapted = pds_adapt_frame(&s->ad, in->now_ms, 1000.0 / s->cp.real, 1000.0 / hz, pds_plan_max_extra(hz, mult, maxr, 30.0));
    if (!s->cur || adapted || mult != s->cmult || in->gen != s->cgen) {
        pds_plan p;
        pds_make_plan_step(hz, mult, maxr, 30.0, s->ad.extra, &p);
        /* FIFO = sync interval 1: past one refresh a frame, the limiter at the exact rate, phase-locked */
        if (p.k >= 1 && p.sync > 1) { p.sync = 1; p.limiter = p.real; }
        s->cgen = in->gen; s->cmult = mult;
        if (!s->cur || !pds_plan_same(&p, &s->cp)) {
            *pace = p.k >= 1 ? p.limiter : 0.0;   /* k = 0: too slow even at k = 1, RFOM_FPS stays */
            if (adapted && s->cur) {
                if (s->ad_log < 64) {
                    char b[224]; pds_adapt_str(&s->ad, &p, &s->cp, b, sizeof b);
                    fprintf(stderr, "[display] fixed-refresh pacing: %s%s\n", b, ++s->ad_log == 64 ? " (further changes not logged)" : "");
                }
            } else if (s->nlog < 16) {
                char b[192]; pds_plan_str(&p, b, sizeof b); s->nlog++;
                fprintf(stderr, "[display] fixed-refresh pacing: %s%s%s%s\n", b, p.k >= 1 ? " -- Vulkan FIFO" : "",
                        p.k >= 2 && !p.uneven ? ", frame limit phase-locked to the refresh" : "",
                        !s->cur && p.k >= 1 ? (s->ad.enabled ? " (steps slower while the PC can't hold it; PORT_PACING_ADAPT=0 = never)"
                                                             : " (PORT_PACING_ADAPT=0: never steps slower)") : "");
            }
        }
        s->cp = p; s->cur = 1;
        s->pll = p.k >= 2 && p.sync < p.k && !p.uneven;   /* uneven: no refresh multiple to lock to */
    }
    if (vs == 0) vs = s->cp.sync;   /* 0 without a plan: presents as set */
    return !vsync && vs;
}

#ifndef R1_PDS_NO_HOST
#ifdef _WIN32
/* project/stubs.cpp (the game exe); defaults when the engine links without it */
void rfom_fps_pacing_set(double fps);
double rfom_fps_target(void);
int rfom_pacing_hold(void);
int rfom_pacing_limiter_live(void);
void r1pds_fps_pacing_set_default(double fps) { (void)fps; }
double r1pds_fps_target_default(void) { return 60.0; }
int r1pds_pacing_hold_default(void) { return 0; }
int r1pds_pacing_limiter_live_default(void) { return 1; }
#pragma comment(linker, "/alternatename:rfom_fps_pacing_set=r1pds_fps_pacing_set_default")
#pragma comment(linker, "/alternatename:rfom_fps_target=r1pds_fps_target_default")
#pragma comment(linker, "/alternatename:rfom_pacing_hold=r1pds_pacing_hold_default")
#pragma comment(linker, "/alternatename:rfom_pacing_limiter_live=r1pds_pacing_limiter_live_default")

static r1_pds_state s_r1_pds;
static HWND volatile s_r1_pds_hwnd;
static HWND r1_pds_game_hwnd(void) { return s_r1_pds_hwnd; }

/* project/stubs.cpp rfom_frame_wait_impl, once a game frame: move the next deadline by this (ms) */
double rfom_pacing_correction_ms(void)
{
    const double c = pds_pace_correction_ms();
    return s_r1_pds.pll ? c : 0.0;
}

/* Before each present's acquire: 1 = the chain must be FIFO although RSX_VSYNC is off. */
static int r1_pds_present(int vsync, int movie, HWND hwnd)
{
    static int mv = -2, mv_env = 0;
    static double qms = 0.0;
    if (hwnd) s_r1_pds_hwnd = hwnd;
    if (mv == -2) {
        const char* e = getenv("RFOM_MOVIE_VSYNC"); const char* f = getenv("RFOM_FPS");
        mv_env = e != NULL;
        if (e) { mv = atoi(e); if (mv < 0) mv = 0; if (mv > 4) mv = 4; }
        else mv = (f && !_stricmp(f, "vrr")) ? 0 : -1;
        LARGE_INTEGER qf; QueryPerformanceFrequency(&qf); qms = 1000.0 / (double)qf.QuadPart;
        pds_start("RFOM_DISPLAY_SYNC", r1_pds_game_hwnd);
    }
    r1_pds_in in;
    memset(&in, 0, sizeof in);
    in.fixed = pds_fixed(); in.provisional = pds_provisional();
    in.hz = pds_hz(); in.gen = pds_gen();
    in.mv = mv; in.mv_env = mv_env;
    if (!movie && in.fixed) {
        in.target = rfom_fps_target(); in.live = rfom_pacing_limiter_live(); in.hold = rfom_pacing_hold();
        LARGE_INTEGER t; QueryPerformanceCounter(&t); in.now_ms = (double)t.QuadPart * qms;
    }
    double pace;
    const int fifo = r1_pds_apply(&s_r1_pds, &in, vsync, movie, &pace);
    if (pace >= 0.0) rfom_fps_pacing_set(pace);
    return fifo;
}

/* After each vkQueuePresentKHR: VRR detection counts the frame; the phase lock notes when it came. */
static void r1_pds_after_present(void)
{
    pds_note_presents(1);
    if (s_r1_pds.pll && !s_r1_pds.movie) pds_note_phase();
}
#endif
#endif
#endif
