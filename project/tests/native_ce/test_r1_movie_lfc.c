/* C5(b): RFOM_MOVIE_LFC repeats on the CE Vulkan present (r1_movie_lfc.h) against OLD
 * movie_lfc_schedule / movie_lfc_fire; the hooks in the generated encoder and main.cpp's idle wait. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r1_movie_lfc.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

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
static int count(const char* s, const char* what)
{
    int n = 0;
    for (const char* p = s; (p = strstr(p, what)) != NULL; p += strlen(what)) n++;
    return n;
}

/* OLD movie_lfc_fire's decisions (us instead of QPC ticks, no swap chain / flip-mode checks). */
static long long o_t0; static double o_per; static int o_k, o_i, o_left; static unsigned o_reps, o_drops;
static void old_schedule(long long t0, double per, int k) { o_left = 0; if (k < 2) return; o_t0 = t0; o_per = per; o_k = k; o_i = 1; o_left = k - 1; }
static int old_fire(long long now)
{
    if (o_left <= 0) return 0;
    const int d = rfom_movie_lfc_due(o_t0, now, o_per, o_k, o_i);
    if (d == 0) return 0;
    if (d < 0) { o_drops += (unsigned)o_left; o_left = 0; return -1; }
    o_reps++; o_i++; o_left--;
    return 1;
}

int main(int argc, char** argv)
{
    const int expect_on = argc > 1 ? atoi(argv[1]) : 1;
    const double per30 = 1e6 / 29.97;
    {   /* env */
        r1_movie_lfc_state s; memset(&s, 0, sizeof s);
        r1_movie_lfc_init(&s, NULL); CHECK(s.on == 1 && s.said_k == -1);
        r1_movie_lfc_init(&s, ""); CHECK(s.on == 1);
        r1_movie_lfc_init(&s, "0"); CHECK(s.on == 0);
        r1_movie_lfc_init(&s, "1"); CHECK(s.on == 1);
    }
    {   /* k per refresh rate (OLD rfom_movie_lfc_count), the first repeat half a period on */
        const double hz[] = { 0.0, 50.0, 60.0, 144.0, 165.0, 240.0 };
        const int want[] = { 1, 1, 2, 2, 2, 2 };
        for (unsigned i = 0; i < sizeof hz / sizeof *hz; i++) {
            r1_movie_lfc_state s; memset(&s, 0, sizeof s);
            r1_movie_lfc_init(&s, NULL);
            CHECK(r1_movie_lfc_schedule(&s, 1, 1, 1000.0, per30, hz[i], -1) == want[i]);
            CHECK(s.left == want[i] - 1);
            if (want[i] == 2) CHECK(r1_movie_lfc_wait(&s, 1000.0) == (long long)(per30 / 2) + 1);
            else CHECK(r1_movie_lfc_wait(&s, 1000.0) == -1);
        }
        r1_movie_lfc_state s; memset(&s, 0, sizeof s);
        r1_movie_lfc_init(&s, NULL);
        CHECK(r1_movie_lfc_schedule(&s, 1, 1, 0.0, 0.0, 144.0, 4) == 4);   /* RFOM_MOVIE_LFC=4, no period yet */
        CHECK(s.left == 3 && s.per_us == RFOM_MOVIE_FRAME_US);
        CHECK(r1_movie_lfc_schedule(&s, 1, 1, 0.0, per30, 144.0, 0) == 1 && s.left == 0);   /* =0: off */
        CHECK(s.lost == 3);
    }
    {   /* due / early / late, against OLD; a real present cancels the rest */
        r1_movie_lfc_state s; memset(&s, 0, sizeof s);
        r1_movie_lfc_init(&s, NULL);
        CHECK(r1_movie_lfc_schedule(&s, 1, 1, 10000.0, 40000.0, 240.0, 4) == 4);   /* slots 10 ms */
        CHECK(r1_movie_lfc_take(&s, 19999.0) == 0 && s.left == 3);
        CHECK(r1_movie_lfc_wait(&s, 19999.0) == 2);
        CHECK(r1_movie_lfc_wait(&s, 20000.0) == 0);
        CHECK(r1_movie_lfc_take(&s, 20000.0) == 1);
        r1_movie_lfc_fired(&s, 1);
        CHECK(s.i == 2 && s.left == 2 && s.reps == 1);
        CHECK(r1_movie_lfc_take(&s, 35001.0) == -1);   /* 5.001 ms late: over half a slot */
        CHECK(s.left == 0 && s.drops == 2);
        CHECK(r1_movie_lfc_wait(&s, 35001.0) == -1 && r1_movie_lfc_take(&s, 40000.0) == 0);
        CHECK(r1_movie_lfc_schedule(&s, 1, 1, 50000.0, 40000.0, 240.0, 4) == 4);
        CHECK(r1_movie_lfc_schedule(&s, 1, 1, 52000.0, 40000.0, 240.0, 4) == 4);   /* early next frame */
        CHECK(s.lost == 3 && s.left == 3 && s.t0_us == 52000.0);
        r1_movie_lfc_fired(&s, 0);
        CHECK(s.lost == 4 && s.i == 2 && s.left == 2);
        /* not kept (the first movie frame, a resized chain): no repeats, the movie goes on */
        CHECK(r1_movie_lfc_schedule(&s, 1, 0, 90000.0, 40000.0, 240.0, 4) == 1);
        CHECK(s.left == 0 && s.running == 1 && s.lost == 6);
        /* gameplay: the movie ends, counts reset */
        CHECK(r1_movie_lfc_schedule(&s, 0, 1, 99000.0, 40000.0, 240.0, 4) == 1);
        CHECK(!s.running && s.left == 0 && s.reps == 0 && s.drops == 0 && s.lost == 0);
    }
    {   /* RFOM_MOVIE_LFC_REPEATS=0: nothing scheduled */
        r1_movie_lfc_state s; memset(&s, 0, sizeof s);
        r1_movie_lfc_init(&s, "0");
        CHECK(r1_movie_lfc_schedule(&s, 1, 1, 1000.0, per30, 144.0, -1) == 1 && s.left == 0);
    }
    {   /* a 30 fps movie at 144 Hz, the walker polling every 100-700 us: OLD's decisions, ~60 presents/s */
        r1_movie_lfc_state s; memset(&s, 0, sizeof s);
        r1_movie_lfc_init(&s, NULL);
        unsigned seed = 777, presents = 0;
        long long t = 100000;
        const long long end = t + 10 * 1000000LL;
        long long next_frame = t;
        double min_gap = 1e9, max_gap = 0.0, last = 0.0;
        while (t < end) {
            if (t >= next_frame) {
                r1_movie_lfc_schedule(&s, 1, 1, (double)t, per30, 144.0, -1);
                old_schedule(t, per30, 2);
                if (last > 0.0) { const double g = (double)t - last; if (g < min_gap) min_gap = g; if (g > max_gap) max_gap = g; }
                last = (double)t; presents++;
                next_frame += (long long)per30;
            }
            seed = seed * 1103515245u + 12345u;
            t += 100 + (long long)((seed >> 16) % 601);
            const int od = old_fire(t);
            const int cd = r1_movie_lfc_take(&s, (double)t);
            CHECK(od == cd);
            if (cd > 0) {
                r1_movie_lfc_fired(&s, 1);
                const double g = (double)t - last;
                if (g < min_gap) min_gap = g;
                if (g > max_gap) max_gap = g;
                last = (double)t; presents++;
            }
        }
        CHECK(s.reps == o_reps && s.drops == o_drops && s.drops == 0);
        CHECK(presents >= 595 && presents <= 602);   /* 59.94/s for 10 s */
        CHECK(min_gap > 15500.0 && max_gap < 17500.0);
    }
    {   /* this run's environment */
        r1_movie_lfc_state s; memset(&s, 0, sizeof s);
        r1_movie_lfc_init(&s, getenv("RFOM_MOVIE_LFC_REPEATS"));
        CHECK((r1_movie_lfc_schedule(&s, 1, 1, 1000.0, per30, 144.0, -1) == 2) == expect_on);
    }
    if (argc > 2 && strcmp(argv[2], "-")) {   /* the generated encoder */
        char* src = slurp(argv[2]);
        CHECK(src != NULL);
        if (src) {
            const char* def = strstr(src, "#define R1_LFC_ENGINE");
            const char* inc = strstr(src, "r1_movie_lfc.h\"");
            const char* mp = strstr(src, "r1_movie_pace.h\"");
            const char* pds = strstr(src, "r1_display_sync.h\"");
            const char* sub = strstr(src, "static void eng_submit(u32 present_surface, int wait)");
            const char* blit = strstr(src, "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);");
            const char* keep = strstr(src, "if (r1_lfc_vrr()) r1_lfc_keep(src, &bl, part);   /* C5(b) */");
            const char* lay = blit ? strstr(blit, "VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);") : NULL;
            const char* pres = strstr(src, "const VkResult pr = vkQueuePresentKHR(s_queue, &pi);");
            const char* after = strstr(src, "r1_pds_after_present();   /* C8 */");
            const char* sched = strstr(src, "r1_lfc_presented(pr);   /* C5(b) */");
            const char* oot = pres ? strstr(pres, "if (pr == VK_ERROR_OUT_OF_DATE_KHR") : NULL;
            CHECK(def && inc && mp && pds && sub && def < inc && mp < inc && pds < inc && inc < sub);
            CHECK(blit && keep && lay && sub < blit && blit < keep && keep < lay);
            CHECK(pres && after && sched && oot && pres < after && after < sched && sched < oot);
            CHECK(count(src, "r1_lfc_keep(") == 1 && count(src, "r1_lfc_presented(") == 1);
            CHECK(count(src, "r1_movie_lfc.h\"") == 1);
            free(src);
        }
    }
    if (argc > 3) {   /* main.cpp: every idle wait wakes for a due repeat, then it goes out */
        char* m = slurp(argv[3]);
        CHECK(m != NULL);
        if (m) {
            CHECK(strstr(m, "extern \"C\" long long r1_movie_lfc_wait_us(void);") != NULL);
            CHECK(strstr(m, "Sleep(lw >= 0 && lw < 4000 ? (DWORD)(lw / 1000) : 4);") != NULL);
            CHECK(strstr(m, "GetTickCount64() - t0 < 2 &&") != NULL);
            CHECK(strstr(m, "if (r1_movie_lfc_wait_us() == 0) break;   /* C5(b)") != NULL);
            CHECK(strstr(m, "fc_us() - next_tick < 0 && r1_movie_lfc_wait_us() != 0") != NULL);
            const char* tick = strstr(m, "        r1_movie_lfc_tick();   /* C5(b)");
            const char* now = tick ? strstr(tick, "long long now = fc_us();") : NULL;
            CHECK(tick && now && now - tick < 200);
            CHECK(count(m, "r1_movie_lfc_tick();") == 1);
            free(m);
        }
    }
    if (fails) { fprintf(stderr, "%d failures\n", fails); return 1; }
    printf("r1_movie_lfc ok (%s)\n", expect_on ? "on" : "off");
    return 0;
}
