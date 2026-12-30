/* C5(c): RFOM_MOVIE_PACE on the CE Vulkan present (r1_movie_pace.h) against OLD movie_pace_hold. */
#define R1_MOVIE_PACE_NO_HOST
#include <stdio.h>
#include <string.h>
#include "r1_movie_pace.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* OLD rsx_d3d12_backend.c movie_pace_hold, verbatim apart from the clock (us, not QPC ticks), the
 * timer wait and the thread/flip/FG checks. */
static double o_prev, o_arr_prev, o_gap_sum; static unsigned o_gap_n; static int o_active;
static double old_hold(int env, int vs, double now)
{
    if (!env || vs != 0 || !o_active || !o_prev) return 0.0;
    if (o_arr_prev) {
        const double g = now - o_arr_prev;
        if (g >= 12000.0 && g <= 100000.0) { o_gap_sum += g; o_gap_n++; }
    }
    o_arr_prev = now;
    const double per_us = o_gap_n >= 8 ? o_gap_sum / o_gap_n : RFOM_MOVIE_FRAME_US;
    double hold = (o_prev + per_us * 0.999 - now);
    if (!(hold > 0.0)) return 0.0;
    const double cap = per_us * 0.4;
    if (hold > cap) hold = cap;
    return hold;
}

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b) { b[fread(b, 1, (size_t)n, f)] = 0; }
    fclose(f);
    return b;
}

int main(int argc, char** argv)
{
    const int expect_on = argc > 1 ? atoi(argv[1]) : 1;
    /* env parse */
    {
        r1_movie_pace_state s; memset(&s, 0, sizeof s);
        r1_movie_pace_init(&s, NULL, NULL); CHECK(s.env == 1 && s.lfc_env == -1);
        r1_movie_pace_init(&s, "", ""); CHECK(s.env == 1 && s.lfc_env == -1);
        r1_movie_pace_init(&s, "0", "0"); CHECK(s.env == 0 && s.lfc_env == 0);
        r1_movie_pace_init(&s, "2", "3"); CHECK(s.env == 1 && s.lfc_env == 3);
    }
    /* in force where OLD's LFC repeats frames: VRR 144/165 Hz yes, 0 Hz / RFOM_MOVIE_LFC=0 / 30 Hz no */
    {
        const double hz[] = { 0.0, 30.0, 50.0, 75.0, 100.0, 144.0, 165.0, 240.0 };
        const int want[] = { 0, 0, 0, 1, 1, 1, 1, 1 };
        for (unsigned i = 0; i < sizeof hz / sizeof *hz; i++) {
            r1_movie_pace_state s; memset(&s, 0, sizeof s);
            r1_movie_pace_init(&s, NULL, NULL);
            r1_movie_pace_presented(&s, 1, 1000.0, hz[i]);
            CHECK(s.active == want[i]);
            r1_movie_pace_init(&s, NULL, "0");
            r1_movie_pace_presented(&s, 1, 34000.0, hz[i]);
            CHECK(!s.active);
        }
    }
    /* a jittery 30 fps movie at 144 Hz: the same holds as OLD frame by frame, and evener presents */
    {
        r1_movie_pace_state s; memset(&s, 0, sizeof s);
        r1_movie_pace_init(&s, NULL, NULL);
        unsigned seed = 12345;
        double t = 100000.0, last_c = 0.0, raw_dev = 0.0, out_dev = 0.0, last_raw = 0.0;
        int held = 0;
        for (int f = 0; f < 300; f++) {
            seed = seed * 1103515245u + 12345u;
            const double jit = ((double)((seed >> 16) % 11001) - 5500.0);   /* +-5.5 ms */
            const double arr = t + jit;
            t += 33366.7;
            const double oh = old_hold(1, 0, arr);
            const double ch = r1_movie_pace_hold_us(&s, 1, arr);
            CHECK(oh == ch);
            held += ch > 0.0;
            const double pres = arr + ch;
            o_prev = pres; o_active = 1;   /* OLD: LFC active at 144 Hz from the first frame */
            r1_movie_pace_presented(&s, 1, pres, 144.0);
            CHECK(s.active && s.prev_us == pres);
            if (f > 20) {
                const double gr = arr - last_raw, gc = pres - last_c;
                raw_dev += (gr - 33366.7) * (gr - 33366.7);
                out_dev += (gc - 33366.7) * (gc - 33366.7);
            }
            last_raw = arr; last_c = pres;
            CHECK(ch <= 0.4 * 33400.0);
        }
        CHECK(held > 100);
        CHECK(out_dev < raw_dev * 0.6);
        CHECK(s.period_us > 33000.0 && s.period_us < 33800.0);
        /* gameplay ends it: no hold, the next movie starts fresh */
        r1_movie_pace_presented(&s, 0, t, 144.0);
        CHECK(!s.active && s.prev_us == 0.0 && s.period_us == 0.0);
        CHECK(r1_movie_pace_hold_us(&s, 1, t + 1000.0) == 0.0);
        CHECK(r1_movie_pace_hold_us(&s, 0, t + 1000.0) == 0.0);
    }
    /* RFOM_MOVIE_PACE=0: never holds */
    {
        r1_movie_pace_state s; memset(&s, 0, sizeof s);
        r1_movie_pace_init(&s, "0", NULL);
        r1_movie_pace_presented(&s, 1, 1000.0, 144.0);
        CHECK(r1_movie_pace_hold_us(&s, 1, 2000.0) == 0.0);
    }
    /* this run's environment */
    {
        r1_movie_pace_state s; memset(&s, 0, sizeof s);
        r1_movie_pace_init(&s, getenv("RFOM_MOVIE_PACE"), getenv("RFOM_MOVIE_LFC"));
        r1_movie_pace_presented(&s, 1, 1000.0, 144.0);
        CHECK((r1_movie_pace_hold_us(&s, 1, 2000.0) > 0.0) == expect_on);
    }
    /* the hook in the generated encoder: once, before CE's pacer */
    if (argc > 2 && strcmp(argv[2], "-")) {
        char* src = slurp(argv[2]);
        CHECK(src != NULL);
        if (src) {
            const char* inc = strstr(src, "r1_movie_pace.h\"");
            const char* call = strstr(src, "r1_movie_pace_frame(&s_r1_mpace,");
            const char* ce = strstr(src, "rsx_present_pace();");
            const char* pres = strstr(src, "vkQueuePresentKHR(s_queue, &pi)");
            CHECK(inc && call && ce && pres && inc < call && call < ce && ce < pres);
            CHECK(call && !strstr(call + 1, "r1_movie_pace_frame(&s_r1_mpace,"));
            CHECK(strstr(src, "!s_r1_movie_fifo && s_r1_imm_ok && !s_r1_mvs.notear && !rsx_present_pace_on()") != NULL);
            free(src);
        }
    }
    if (fails) { fprintf(stderr, "%d failures\n", fails); return 1; }
    printf("r1_movie_pace ok (%s)\n", expect_on ? "on" : "off");
    return 0;
}
