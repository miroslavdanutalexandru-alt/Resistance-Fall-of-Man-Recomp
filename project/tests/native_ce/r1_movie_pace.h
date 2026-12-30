/* C5(c): OLD RFOM_MOVIE_PACE (rsx_d3d12_backend.c movie_pace_hold 3197-3242, movie_lfc_after_present
 * 3104-3126) for the CE Vulkan present.
 *
 * The game hands movie frames over 28-39 ms apart, and presenting each one on arrival shows that
 * jitter on a VRR screen as judder. On the VRR movie path (v-sync off, no FIFO movie chain, tearing
 * presents, and a refresh rate where OLD's LFC would repeat frames: rfom_movie_lfc_count >= 2) a frame
 * that comes early waits on the presenting thread until its slot: the last movie present + the movie's
 * average arrival period x 0.999 (8+ gaps of 12-100 ms, else 29.97 fps), at most 40% of a period. A
 * late frame goes out at once and the slots follow it. RFOM_MOVIE_PACE=0 turns it off; RFOM_MOVIE_LFC=0
 * (OLD: LFC off) turns it off as well, as OLD only held while LFC was active.
 * OLD's LFC repeats (RFOM_MOVIE_LFC presents between frames) are not ported: CE presents from the
 * thread that walks the command buffer, with no idle thread to send them. */
#ifndef R1_MOVIE_PACE_H
#define R1_MOVIE_PACE_H
#include <stdlib.h>
#include "../../rfom_movie_pace.h"

typedef struct {
    int init, env, lfc_env, active;
    double prev_us;      /* the last movie present (OLD s_lfc_prev), 0 = none */
    double period_us;    /* OLD s_lfc_period_us (rfom_movie_period_update) */
    double arr_prev_us;  /* the last arrival at the hold (OLD s_mpace_arr_prev) */
    double gap_sum; unsigned gap_n;
    unsigned holds; double hold_sum_us, hold_max_us;
} r1_movie_pace_state;

static void r1_movie_pace_init(r1_movie_pace_state* s, const char* pace, const char* lfc)
{
    s->init = 1;
    s->env = (pace && *pace) ? (atoi(pace) != 0) : 1;
    s->lfc_env = (lfc && *lfc) ? atoi(lfc) : -1;
    if (s->lfc_env < -1) s->lfc_env = -1;
}

/* Before the present (OLD movie_pace_hold): how long this frame waits, in us (0 = none). vrr = a movie
 * frame on the VRR path. */
static double r1_movie_pace_hold_us(r1_movie_pace_state* s, int vrr, double now_us)
{
    if (!s->env || !vrr || !s->active || !(s->prev_us > 0.0)) return 0.0;
    if (s->arr_prev_us > 0.0) {
        const double g = now_us - s->arr_prev_us;
        if (g >= 12000.0 && g <= 100000.0) { s->gap_sum += g; s->gap_n++; }
    }
    s->arr_prev_us = now_us;
    const double per_us = s->gap_n >= 8 ? s->gap_sum / s->gap_n : RFOM_MOVIE_FRAME_US;
    double hold = s->prev_us + per_us * 0.999 - now_us;
    if (!(hold > 0.0)) return 0.0;
    const double cap = per_us * 0.4;
    return hold > cap ? cap : hold;
}

/* At the present, after any hold (OLD movie_lfc_after_present + movie_lfc_schedule's k): the movie
 * cadence and whether the hold is in force; a frame off the VRR movie path ends the movie. hz = the
 * display's refresh rate (0 unknown). */
static void r1_movie_pace_presented(r1_movie_pace_state* s, int vrr, double now_us, double hz)
{
    if (!vrr) {
        s->active = 0; s->prev_us = 0.0; s->period_us = 0.0;
        return;
    }
    if (s->prev_us > 0.0) s->period_us = rfom_movie_period_update(s->period_us, now_us - s->prev_us);
    s->prev_us = now_us > 0.0 ? now_us : 1.0;
    const double per = s->period_us > 0.0 ? s->period_us : RFOM_MOVIE_FRAME_US;
    s->active = rfom_movie_lfc_count(1e6 / per, hz, s->lfc_env) >= 2;
}

#ifndef R1_MOVIE_PACE_NO_HOST
#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
static double r1_movie_pace_now_us(void)
{
    static LARGE_INTEGER f;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)(f.QuadPart ? f.QuadPart : 1);
}
/* OLD's wait: a high-resolution waitable timer, the last 0.3 ms spun. */
static void r1_movie_pace_wait(double until_us)
{
    static HANDLE tmr; static int no_tmr;
    if (!tmr && !no_tmr) {
        tmr = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!tmr) tmr = CreateWaitableTimerW(NULL, FALSE, NULL);
        if (!tmr) no_tmr = 1;
    }
    for (;;) {
        const double left = until_us - r1_movie_pace_now_us();
        if (left <= 0.0) break;
        if (left < 300.0 || !tmr) { YieldProcessor(); continue; }
        LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((left - 500.0) * 10.0) - 1;
        if (!SetWaitableTimer(tmr, &due, 0, NULL, NULL, FALSE)) { no_tmr = 1; continue; }
        WaitForSingleObject(tmr, 50);
    }
}
/* eng_submit, just before the present. */
static void r1_movie_pace_frame(r1_movie_pace_state* s, int vrr, double per_us)
{
    if (!s->init) r1_movie_pace_init(s, getenv("RFOM_MOVIE_PACE"), getenv("RFOM_MOVIE_LFC"));
    const int was = s->active;
    double now = r1_movie_pace_now_us();
    const double hold = r1_movie_pace_hold_us(s, vrr, now);
    if (hold > 0.0) {
        r1_movie_pace_wait(now + hold);
        now = r1_movie_pace_now_us();
        s->holds++; s->hold_sum_us += hold;
        if (hold > s->hold_max_us) s->hold_max_us = hold;
    }
    r1_movie_pace_presented(s, vrr, now, per_us > 0.0 ? 1e6 / per_us : 0.0);
    static int said;
    if (s->env && was != s->active && said < 32) {
        said++;
        if (s->active)
            fprintf(stderr, "[rsx engine/vulkan] movie pace: on (VRR movie at %.2f Hz; RFOM_MOVIE_PACE=0 = off)\n",
                    per_us > 0.0 ? 1e6 / per_us : 0.0);
        else
            fprintf(stderr, "[rsx engine/vulkan] movie pace: off, %u frames held (mean %.2f ms, max %.2f ms)\n",
                    s->holds, s->holds ? s->hold_sum_us / s->holds / 1000.0 : 0.0, s->hold_max_us / 1000.0);
        if (!s->active) { s->holds = 0; s->hold_sum_us = s->hold_max_us = 0.0; }
    }
}
#else
static void r1_movie_pace_frame(r1_movie_pace_state* s, int vrr, double per_us) { (void)s; (void)vrr; (void)per_us; }
#endif
#endif
#endif
