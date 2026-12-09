/* RFOM_LIMITER_DEADLINE: rfom_limiter_deadline.h against the old "period after
 * the previous stamp" wait, with jittery frame times. Frame model (game.elf
 * func_001E5D0C): stamp -> game work -> limiter wait -> flip call -> stamp; the
 * game clock (func_001EAA40) steps clamp(stamp delta, min, max). */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "../rfom_limiter_deadline.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

#define TB 79800000.0                         /* timebase ticks per second */
static const uint64_t T = 1330000;            /* (uint64)(1/60 s * TB), as the hook computes it */

static uint32_t rng = 12345;
static double urand(void) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 16777216.0; }
static uint64_t ms(double v) { return (uint64_t)(v * 79800.0); }

typedef struct { double fps; double game_s, real_s, over_max_s; unsigned short_frames, frames; double worst_ms; } result;

/* mode 0 = old wait, 1 = deadline. work(i) = game work of frame i in ms. */
static result run(int mode, unsigned n, double (*work)(unsigned))
{
    rfom_dl_state s = { 0, 0 };
    const uint64_t floor = (uint64_t)((double)T * RFOM_DL_FLOOR);
    const uint64_t dmin = mode ? floor : T, dmax = 2 * T;
    uint64_t now = 1000000, last = now;
    double game = 0.0; result r = { 0 };
    const uint64_t t0 = last;
    rng = 12345;   /* the same frame times for both modes */
    for (unsigned i = 0; i < n; i++) {
        now += ms(work(i));
        const uint64_t end = mode ? rfom_dl_wait_end(&s, now, last, T, floor) : last + T;
        if (end > now) now = end + ms(urand() * 0.05);            /* timer + spin wake-up overshoot */
        now += ms(0.1 + urand() * 0.5);                            /* flip call (func_0007F7A0) */
        const uint64_t dt = now - last;
        const uint64_t step = dt < dmin ? dmin : dt > dmax ? dmax : dt;
        game += step / TB;
        if (dt > dmax) r.over_max_s += (dt - dmax) / TB;   /* the game slows down past its max step (as on the PS3) */
        if (dt < (uint64_t)((double)T * RFOM_DL_FLOOR)) r.short_frames++;
        if (dt / 79800.0 > r.worst_ms) r.worst_ms = dt / 79800.0;
        last = now;
    }
    r.frames = n;
    r.real_s = (last - t0) / TB;
    r.game_s = game;
    r.fps = n / r.real_s;
    return r;
}

static double w_jitter(unsigned i) { (void)i; return 6.0 + urand() * 9.0; }            /* 6-15 ms */
static double w_tight(unsigned i) { (void)i; return 14.0 + urand() * 2.3; }            /* 14-16.3 ms */
static double w_hitch(unsigned i) { return (i % 600 == 300) ? 45.0 : 6.0 + urand() * 9.0; }  /* a 45 ms hitch every 10 s */
static double w_small_lag(unsigned i) { return (i % 60 == 30) ? 19.0 : 6.0 + urand() * 6.0; } /* 1/s a frame 2-3 ms late */
static double w_slow(unsigned i) { (void)i; return 18.0 + urand() * 4.0; }             /* can't hold 60 */

int main(void)
{
    const unsigned N = 36000;   /* 10 minutes at 60 */
    result o = run(0, N, w_jitter), d = run(1, N, w_jitter);
    printf("jitter 6-15 ms: old %.3f fps, deadline %.4f fps (game %.4f s / real %.4f s)\n", o.fps, d.fps, d.game_s, d.real_s);
    CHECK(o.fps < 59.9);
    CHECK(fabs(d.fps - 60.0) < 0.005);
    CHECK(fabs(d.game_s - d.real_s) < 1e-6);
    CHECK(fabs(o.game_s - o.real_s) < 1e-6);

    o = run(0, N, w_tight); d = run(1, N, w_tight);
    printf("tight 14-16.3 ms: old %.3f fps, deadline %.4f fps, game-real %.2e s\n", o.fps, d.fps, d.game_s - d.real_s);
    CHECK(d.fps > o.fps);
    CHECK(fabs(d.fps - 60.0) < 0.02);
    CHECK(fabs(d.game_s - d.real_s) < 1e-6);

    o = run(0, N, w_small_lag); d = run(1, N, w_small_lag);
    printf("small lag 1/s: old %.3f fps, deadline %.4f fps, game-real %.2e s\n", o.fps, d.fps, d.game_s - d.real_s);
    CHECK(fabs(d.fps - 60.0) < 0.005);       /* the 2-3 ms are caught up */
    CHECK(fabs(d.game_s - d.real_s) < 1e-6);

    d = run(1, N, w_hitch);
    o = run(0, N, w_hitch);
    printf("45 ms hitch / 10 s: old %.3f fps, deadline %.3f fps, frames under the floor %u, game-(real-over max) %.2e s\n", o.fps, d.fps, d.short_frames, d.game_s - (d.real_s - d.over_max_s));
    CHECK(d.short_frames == 0);
    CHECK(fabs(d.game_s - (d.real_s - d.over_max_s)) < 1e-6);
    CHECK(d.fps > o.fps);
    { /* after a hitch: resync, no burst -- no frame shorter than the floor */
        rfom_dl_state s = { 0, 0 };
        const uint64_t floor = (uint64_t)((double)T * RFOM_DL_FLOOR);
        uint64_t now = 1000000, last = now, end;
        for (int i = 0; i < 10; i++) { now += ms(5); end = rfom_dl_wait_end(&s, now, last, T, floor); if (end > now) now = end; last = now; }
        now += ms(45);                                  /* hitch: ~2.7 periods */
        end = rfom_dl_wait_end(&s, now, last, T, floor);
        CHECK(end <= now);                              /* no wait */
        CHECK(s.deadline == now);                       /* grid resynced to now */
        last = now; now += ms(1);
        end = rfom_dl_wait_end(&s, now, last, T, floor);
        CHECK(end == last + T);                         /* next frame: a full period, no catch-up burst */
        /* one frame 3 ms late: the next ends 3 ms early, but not before the floor */
        last = end; now = last + ms(3) + ms(16.67);
        const uint64_t grid = s.deadline + T;
        end = rfom_dl_wait_end(&s, now, last, T, floor);
        CHECK(end < now);                               /* late: no wait */
        last = now + ms(0.2); now = last + ms(2);
        end = rfom_dl_wait_end(&s, now, last, T, floor);
        CHECK(end == grid + T);                         /* back on the grid */
        CHECK(end - last >= floor);
        /* period change resyncs */
        end = rfom_dl_wait_end(&s, end, end, T * 2, floor * 2);
        CHECK(s.period == T * 2);
    }

    { /* glue: when the grid and the lowered min step apply, and the limiter's exact undo */
        CHECK(rfom_dl_use(1, 0.0, 0) == 1);
        CHECK(rfom_dl_use(0, 0.0, 0) == 0);          /* RFOM_LIMITER_DEADLINE=0 */
        CHECK(rfom_dl_use(1, 55.0, 0) == 0);         /* fixed-refresh pacing */
        CHECK(rfom_dl_use(1, 0.0, 16667) == 0);      /* Reflex frame limit */
        CHECK(rfom_dl_use(1, 41.25, 6060) == 0);
        const float mins[] = { 1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 90.0f, 1.0f / 144.0f, 1.0f / 165.0f,
                               1.0f / 240.0f, (float)(1.0 / 59.94), 1.0f / 41.25f, 1.0f / 1000.0f };
        for (unsigned i = 0; i < sizeof mins / sizeof mins[0]; i++) {
            const double v = (double)mins[i];
            /* skipped modes: the min step and the target are bit-identical to the old path */
            const double sk = rfom_dl_min_step(v, 0);
            CHECK(memcmp(&sk, &v, sizeof v) == 0);
            const uint64_t old_t = (uint64_t)(v * TB);
            CHECK(rfom_dl_period((uint64_t)(sk * TB), 0) == old_t);
            /* grid mode: the hook's truncated target of 0.75 x min un-scales to the old period +-1 tick (12.5 ns) */
            const uint64_t p = rfom_dl_period((uint64_t)(rfom_dl_min_step(v, 1) * TB), 1);
            CHECK(p + 1 >= old_t && p <= old_t + 1);
        }
    }

    o = run(0, 6000, w_slow); d = run(1, 6000, w_slow);
    printf("slow 18-22 ms: old %.3f fps, deadline %.3f fps\n", o.fps, d.fps);
    CHECK(fabs(o.fps - d.fps) < 0.01);       /* nothing to wait for: identical */
    CHECK(fabs(d.game_s - (d.real_s - d.over_max_s)) < 1e-6);

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
