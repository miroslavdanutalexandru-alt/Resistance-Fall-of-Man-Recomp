// port_frametime.h statistics: average, 1% / 0.1% lows from the histogram,
// stalls kept apart, worst-spike list, histogram rows, marker window, report
// text, and which old frametimes_*.txt files are pruned.
#include "port_frametime.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int g_fail = 0, g_n = 0;
static void check(bool ok, const char* what)
{
    g_n++;
    if (!ok) g_fail++;
    printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
}
static bool near(double a, double b, double eps) { return fabs(a - b) <= eps; }

/* port_frametime.h: the recorder's walk through the phases (port_ft_present): a phase at each present
 * (phase_at), each interval classified by the phases at both ends (stats_interval); times in ms */
struct FtSim { port_ft::Stats* s; int prev; uint64_t prev_play, now; };
static void ft_sim(FtSim* m, double ms, int preload, uint64_t play)
{
    m->now += (uint64_t)ms;
    const int ph = port_ft::phase_at(preload, 1, play, m->prev_play, m->now);
    port_ft::stats_interval(m->s, m->prev, ph, ms, m->now / 1000.0);
    m->prev = ph;
    m->prev_play = play;
}
/* shader preload (5 x 500 ms, then an 800 ms first frame), 200 frames of play and a 300 ms in-play hitch,
 * a loading screen (the in-play tick stops: in play for 1.5 s more, then 7 frames, a 3 s freeze and the first
 * frame back are left out), a 1.2 s in-play hang (a stall) and 100 frames of play */
static void ft_sim_session(port_ft::Stats* s)
{
    using namespace port_ft;
    FtSim m = { s, PH_PRELOAD, 0, 10000 };
    for (int i = 0; i < 5; i++) ft_sim(&m, 500.0, 1, 0);
    ft_sim(&m, 800.0, 0, m.now + 800);
    for (int i = 0; i < 200; i++) ft_sim(&m, 16.0, 0, m.now + 16);
    ft_sim(&m, 300.0, 0, m.now + 300);
    const uint64_t last = m.now;
    for (int i = 0; i < 100; i++) ft_sim(&m, 16.0, 0, last);
    ft_sim(&m, 3000.0, 0, last);
    ft_sim(&m, 40.0, 0, m.now + 40);
    ft_sim(&m, 1200.0, 0, m.now + 1200);
    for (int i = 0; i < 100; i++) ft_sim(&m, 16.0, 0, m.now + 16);
}

int main()
{
    using namespace port_ft;
    static Stats s;
    memset(&s, 0, sizeof s);
    // 990 frames at 16.6 ms, 9 at 33.3, one at 100: 1% low = average of the slowest 10
    for (int i = 0; i < 990; i++) stats_add(&s, 16.6, i * 0.0166);
    for (int i = 0; i < 9; i++) stats_add(&s, 33.3, 20.0 + i);
    stats_add(&s, 100.0, 42.5);
    stats_add(&s, 1500.0, 50.0);   // a stall: not a frame
    stats_add(&s, -1.0, 51.0);     // ignored
    check(s.n == 1000, "frames counted, stall and negative left out");
    check(s.stalls == 1 && s.nstall == 1 && near(s.stall_ms, 1500.0, 1e-9), "stall counted apart");
    check(near(s.sum / s.n, (990 * 16.6 + 9 * 33.3 + 100.0) / 1000.0, 1e-9), "average");
    double l1, p99, l01, p999;
    stats_low(&s, 0.01, &l1, &p99);
    stats_low(&s, 0.001, &l01, &p999);
    check(near(l1, (9 * 33.3 + 100.0) / 10.0, 1e-6), "1% low = mean of the slowest 10");
    check(near(l01, 100.0, 1e-6), "0.1% low = the slowest frame");
    check(p99 > 33.2 && p99 <= 33.5, "p99 at the 33.3 ms bucket");
    check(near(p999, 100.0, 0.11), "p99.9 at the worst frame");
    check(s.ntop == TOP && near(s.max, 100.0, 1e-9), "top list full, max");
    {
        Spike t[TOP]; memcpy(t, s.top, sizeof t);
        sort_spikes(t, TOP, 0);
        check(near(t[0].ms, 100.0, 1e-4) && near(t[0].t, 42.5, 1e-4) && near(t[1].ms, 33.3, 1e-4) &&
              near(t[9].ms, 33.3, 1e-4) && near(t[10].ms, 16.6, 1e-4), "worst spikes in order with their time");
    }
    {
        uint64_t rows[HIST_ROWS]; hist_rows(&s, rows);
        uint64_t tot = 0; for (int r = 0; r < HIST_ROWS; r++) tot += rows[r];
        check(rows[2] == 990 && rows[5] == 9 && rows[8] == 1 && tot == 1000, "histogram rows (16.6 / 33.3 / 100 ms)");
    }
    {
        static Stats e; memset(&e, 0, sizeof e);
        stats_add(&e, 300.0, 1.0);   // beyond the fine buckets, still a frame
        stats_low(&e, 0.01, &l1, &p99);
        check(e.n == 1 && near(l1, 300.0, 1e-9) && near(p99, 300.0, 1e-9), "frame over 250 ms: last bucket, exact");
        stats_low(&s, 0.5, &l1, &p99);
        check(l1 > 16.6 && l1 < 20.0, "50% low mixes partial buckets");
    }
    {
        static char buf[64 * 1024];
        Info in{}; in.title = "Resistance 2"; in.exe = "R2.exe"; in.session = "20260101_120000";
        in.reasons = "exit"; in.marker_key = "Scroll Lock"; in.start = 0; in.duration_s = 60.0;
        const size_t n = format_report(&s, &in, "  MARKER #1 ...\n", buf, sizeof buf);
        check(n == strlen(buf) && strstr(buf, "1% low") && strstr(buf, "0.1% low") && strstr(buf, "worst 20 frames") &&
              strstr(buf, "longest stalls") && strstr(buf, "MARKER #1") && strstr(buf, "histogram"), "report text sections");
        char tiny[64];
        const size_t m = format_report(&s, &in, "", tiny, sizeof tiny);
        check(m < sizeof tiny && strlen(tiny) == m, "report truncates safely");
    }
    {
        static float ring[RING];
        for (int i = 0; i < 300; i++) ring[i] = 10.0f;   // 3 s of 10 ms frames
        ring[299] = 40.0f;
        char line[MARK_LEN];
        format_marker(3, 12.5, 0, ring, 300, line, sizeof line);
        check(strstr(line, "MARKER #3") && strstr(line, "197 frames") && strstr(line, "worst 40.00 ms") &&
              strstr(line, "1 over 25 ms"), "marker: last 2 s of frames");
        format_marker(1, 0.0, 0, ring, 0, line, sizeof line);
        check(strstr(line, "0 frames") != NULL, "marker: no frames yet");
    }
    {
        const char* names[] = { "frametimes_20260103_000000.txt", "frametimes_20260101_000000_ResistanceFoMGame.txt",
                                "frametimes_20260105_000000.txt", "frametimes_20260102_000000.txt", "frametimes_20260104_000000.txt" };
        int del[8];
        const int nd = prune_plan(names, 5, 3, del, 8);
        check(nd == 2 && ((del[0] == 1 && del[1] == 3) || (del[0] == 3 && del[1] == 1)), "prune: the two oldest of five");
        check(prune_plan(names, 5, 10, del, 8) == 0, "prune: under the limit");
    }
    {
        static Stats x; memset(&x, 0, sizeof x);
        ft_sim_session(&x);
        x.first_t = 4.5f;
        check(x.n == 200 + 1 + 93 + 100 && near(x.max, 300.0, 1e-9) && x.stalls == 1 && x.ex_n[EX_PRELOAD] == 6 &&
              near(x.ex_ms[EX_PRELOAD], 3300.0, 0.01) && x.ex_n[EX_IDLE] == 9 && near(x.ex_ms[EX_IDLE], 3152.0, 0.01),
              "preload, loading screen and the first frame after them left out; in-play hitch and hang kept");
        static char buf[64 * 1024];
        Info in{}; in.title = "Resistance"; in.duration_s = 60.0;
        format_report(&x, &in, "", buf, sizeof buf);
        check(strstr(buf, "excluded:  shader preload 3.3 s (6 frames), menus / loading / movies 3.2 s (9 frames)") &&
              strstr(buf, "first frame: 4.5 s") && strstr(buf, "worst       300.00 ms"), "report shows the excluded time apart");
        PlayInput pi = {};
        const uint64_t p0 = play_tick(&pi, 100, 500, 0, 0, 1000), p1 = play_tick(&pi, 100, 500, 0, 0, 2000);
        const uint64_t p2 = play_tick(&pi, 100, 600, 0, 0, 3000), p3 = play_tick(&pi, 100, 600, 40, 0, 4000);
        check(p0 == 100 && p1 == 100 && p2 == 3000 && p3 == 4000 && play_tick(&pi, 5000, 600, 0, 0, 5000) == 5000 &&
              phase_at(0, 0, 0, 0, 9000) == PH_PLAY && phase_at(1, 1, 8999, 0, 9000) == PH_PRELOAD,
              "look input (turrets, vehicles) counts as play; no tick = play");
    }
    printf("%d/%d passed\n", g_n - g_fail, g_n);
    return g_fail ? 1 : 0;
}
