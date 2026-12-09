/*
 * test_audio_limit - audio_limit.h: the old step limiter vs the smooth one on a loud synthetic mix
 * (bass line, explosion bursts, a sustained 7.1-fold-loud passage), 256-sample stereo blocks as cellAudio.c.
 * Counts gain discontinuities (the per-sample gain y/x jumping), samples over full scale (hard-clipped after
 * the limiter) and the click energy (second difference of y beyond what the gained input has).
 * Build: clang-cl /nologo test_audio_limit.c  (exit 0 = ALL PASSED)
 */
#include "../audio_limit.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: " __VA_ARGS__); printf("\n"); g_fail++; } } while (0)

#define RATE 48000
#define SECS 120
#define NS 256
#define OC 2
#define N (RATE * SECS)

static float g_x[N * OC], g_y[N * OC];
static unsigned g_rng = 12345u;
static float rnd(void) { g_rng = g_rng * 1664525u + 1013904223u; return (float)(g_rng >> 8) / 16777216.0f; }

static void make_mix(void)
{
    const double pi = 3.14159265358979;
    double burst_amp = 0.0, next_burst = 0.5;
    for (int i = 0; i < N; i++) {
        const double t = (double)i / RATE;
        double s = 0.45 * sin(2 * pi * 55.0 * t) + 0.15 * sin(2 * pi * 220.0 * t + 0.3);
        if (t >= next_burst) { burst_amp = 1.2 + 1.8 * rnd(); next_burst = t + 0.4 + 1.6 * rnd(); }
        burst_amp *= 0.99985;   /* ~140 ms decay */
        const double n1 = (rnd() - 0.5) * 2.0, n2 = (rnd() - 0.5) * 2.0;
        double l = s + burst_amp * (0.6 * n1 + 0.4 * sin(2 * pi * 70.0 * t));
        double r = s + burst_amp * (0.6 * n2 + 0.4 * sin(2 * pi * 70.0 * t));
        const double ph = fmod(t, 20.0);   /* every 20 s: 3 s of a fold summing to ~2.4x (movie bass) */
        if (ph >= 10.0 && ph < 13.0) { const double m = 2.4 * sin(2 * pi * 45.0 * t); l += m; r += m; }
        g_x[i * OC] = (float)l; g_x[i * OC + 1] = (float)r;
    }
}

typedef struct { int limited, overs, clips, jumps; double max_jump, click; } Stats;

static Stats run(int smooth)
{
    Stats st = {0};
    float g = 1.0f;
    for (int i = 0; i < N * OC; i++) g_y[i] = g_x[i];
    for (int b = 0; b + NS <= N; b += NS)
        st.limited += smooth ? audio_limit_block_smooth(g_y + b * OC, NS, OC, &g) : audio_limit_block_step(g_y + b * OC, NS, OC, &g);
    double gprev = -1.0;
    for (int i = 0; i < N; i++) {
        for (int o = 0; o < OC; o++) {
            const float y = g_y[i * OC + o];
            if (fabsf(y) > AUDIO_LIM_CEIL + 1e-4f) st.overs++;
            if (fabsf(y) > 1.0f) st.clips++;
        }
        /* the gain this sample got (both channels carry the same gain) */
        const float x = g_x[i * OC], y = g_y[i * OC];
        if (fabsf(x) > 0.05f) {
            const double gi = (double)y / x;
            if (gprev >= 0.0) { const double j = fabs(gi - gprev); if (j > st.max_jump) st.max_jump = j; if (j > 0.05) st.jumps++; }
            gprev = gi;
        } else gprev = -1.0;
        /* click energy: y'' minus (gain * x)'' with the gain held over the three samples */
        if (i >= 2 && fabsf(g_x[(i - 1) * OC]) > 1e-3f) {
            const double gm = (double)g_y[(i - 1) * OC] / g_x[(i - 1) * OC];
            const double y2 = g_y[i * OC] - 2.0 * g_y[(i - 1) * OC] + g_y[(i - 2) * OC];
            const double x2 = gm * (g_x[i * OC] - 2.0 * g_x[(i - 1) * OC] + g_x[(i - 2) * OC]);
            st.click += (y2 - x2) * (y2 - x2);
        }
    }
    return st;
}

int main(void)
{
    make_mix();
    const Stats a = run(0), s = run(1);
    printf("step   (AUDIO_LIMIT_SMOOTH=0): limited %d blocks, gain jumps > 0.05: %d (max %.3f), over ceiling %d, clipped %d, click energy %.3f\n",
           a.limited, a.jumps, a.max_jump, a.overs, a.clips, a.click);
    printf("smooth (default)             : limited %d blocks, gain jumps > 0.05: %d (max %.3f), over ceiling %d, clipped %d, click energy %.3f\n",
           s.limited, s.jumps, s.max_jump, s.overs, s.clips, s.click);
    CHECK(a.jumps > 100, "the mix should make the old limiter step (%d)", a.jumps);
    CHECK(s.jumps * 10 < a.jumps, "smooth gain jumped too often (%d vs %d)", s.jumps, a.jumps);   /* only at loud block starts */
    CHECK(s.click < a.click * 0.25, "click energy not down 4x (%.3f vs %.3f)", s.click, a.click);
    CHECK(s.clips == 0 && s.overs == 0, "smooth clipped (%d) / over the ceiling (%d)", s.clips, s.overs);
    CHECK(s.limited > 0, "smooth never limited");

    /* a steady over-loud tone: both settle at the ceiling, smooth never over it after the first block */
    {
        float b[NS * OC], g = 1.0f; int over = 0;
        for (int blk = 0; blk < 200; blk++) {
            for (int i = 0; i < NS; i++) b[i * OC] = b[i * OC + 1] = 2.0f * (float)sin(0.05 * (blk * NS + i));
            audio_limit_block_smooth(b, NS, OC, &g);
            if (blk) for (int i = 0; i < NS * OC; i++) if (fabsf(b[i]) > AUDIO_LIM_CEIL + 1e-4f) over++;
        }
        CHECK(over == 0 && fabsf(g - AUDIO_LIM_CEIL / 2.0f) < 0.01f, "steady tone: %d over, g %.4f", over, g);
    }
    /* a loud onset after quiet (3x tone): the old limiter clips nothing in the onset block, the smooth one must not either */
    {
        int clip_old = 0, clip_new = 0;
        for (int smooth = 0; smooth < 2; smooth++) {
            float b[NS * OC], g = 1.0f;
            for (int blk = 0; blk < 8; blk++) {
                const float amp = blk < 4 ? 0.3f : 3.0f;
                for (int i = 0; i < NS; i++) b[i * OC] = b[i * OC + 1] = amp * (float)sin(0.3 * (blk * NS + i) + 1.0);
                if (smooth) audio_limit_block_smooth(b, NS, OC, &g); else audio_limit_block_step(b, NS, OC, &g);
                if (blk == 4) for (int i = 0; i < NS * OC; i++) if (fabsf(b[i]) > 1.0f) { if (smooth) clip_new++; else clip_old++; }
            }
        }
        printf("3x onset: clipped old %d, smooth %d\n", clip_old, clip_new);
        CHECK(clip_old == 0 && clip_new == 0, "3x onset clipped (old %d, smooth %d)", clip_old, clip_new);
    }
    /* quiet input: unity gain, untouched */
    {
        float b[NS * OC], g = 1.0f; int diff = 0;
        for (int i = 0; i < NS * OC; i++) b[i] = 0.5f * (float)sin(0.1 * i);
        CHECK(audio_limit_block_smooth(b, NS, OC, &g) == 0 && g == 1.0f, "quiet block limited");
        for (int i = 0; i < NS * OC; i++) if (b[i] != 0.5f * (float)sin(0.1 * i)) diff++;
        CHECK(diff == 0, "quiet block changed (%d)", diff);
    }
    printf(g_fail ? "%d FAILED\n" : "ALL PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
