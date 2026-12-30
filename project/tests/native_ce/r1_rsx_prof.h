/* D1: OLD F3 overlay RSX line (rsx_d3d12_backend.c rsx_prof_enable / rsx_prof_sample 1553-1568, the
 * drawprof window) for the CE Vulkan engine: 0.5 s windows of presented frames/s, draws per frame and
 * CPU us per draw. OLD timed record + prepass + replay per draw; CE records draws on the walker
 * (rsx_draw_engine.c) and encodes them in eng_encode_records, and the encode is what is timed here.
 * Only counts while the overlay (F3) or the benchmark asks (rsx_prof_enable). */
#ifndef R1_RSX_PROF_H
#define R1_RSX_PROF_H

typedef struct {
    volatile int on, reset;
    double t0_us, enc_us;
    unsigned long long draws, frames;
    volatile long seq;
    double fps, dpf, upd;
} r1_rsx_prof;

static void r1_rsx_prof_set(r1_rsx_prof* p, int on)
{
    if (on && !p->on) p->reset = 1;
    p->on = on ? 1 : 0;
}

/* After one eng_encode_records: draws encoded and the CPU time it took. */
static void r1_rsx_prof_encoded(r1_rsx_prof* p, unsigned draws, double us)
{
    if (!p->on || p->reset) return;
    p->draws += draws;
    p->enc_us += us > 0.0 ? us : 0.0;
}

/* At each present: closes a window every 0.5 s (OLD s_ov_fps / s_ov_dpf / s_ov_upd). */
static void r1_rsx_prof_frame(r1_rsx_prof* p, double now_us)
{
    if (!p->on) return;
    if (p->reset || !(p->t0_us > 0.0)) {
        p->reset = 0; p->t0_us = now_us > 0.0 ? now_us : 1.0;
        p->draws = p->frames = 0; p->enc_us = 0.0;
        return;
    }
    p->frames++;
    const double el = now_us - p->t0_us;
    if (el < 500000.0) return;
    const double fr = (double)p->frames;
    p->fps = fr * 1e6 / el;
    p->dpf = (double)p->draws / fr;
    p->upd = p->draws ? p->enc_us / (double)p->draws : 0.0;
    p->seq++;
    p->t0_us = now_us; p->draws = p->frames = 0; p->enc_us = 0.0;
}

static int r1_rsx_prof_get(const r1_rsx_prof* p, double* fps, double* dpf, double* upd)
{
    if (!p->seq) return 0;
    *fps = p->fps; *dpf = p->dpf; *upd = p->upd;
    return 1;
}

#ifndef R1_RSX_PROF_NO_HOST
#ifdef _WIN32
#include <windows.h>
static double r1_rsx_prof_now_us(void)
{
    static LARGE_INTEGER f;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)(f.QuadPart ? f.QuadPart : 1);
}
#else
static double r1_rsx_prof_now_us(void) { return 0.0; }
#endif
#endif
#endif
