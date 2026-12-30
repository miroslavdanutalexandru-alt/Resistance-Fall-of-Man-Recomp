/* C5: RFOM_MOVIE_VSYNC on the CE Vulkan present (r1_movie_vsync.h) against OLD present_blit. */
#define R1_MOVIE_VSYNC_NO_HOST
#include "r1_movie_vsync.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int old_ieq(const char* a, const char* b) { return !_stricmp(a, b); }
/* OLD rsx_d3d12_backend.c present_blit, verbatim apart from the names: the RFOM_MOVIE_VSYNC parse
 * and the interval chosen for a movie present (vs 0 before, the value after). */
static void old_parse(const char* e, const char* f, int* mv_out, int* env_out)
{
    int mv, mv_env;
    mv_env = e != NULL;
    if (e) { mv = atoi(e); if (mv < 0) mv = 0; }
    else mv = (f && old_ieq(f, "vrr")) ? 0 : -1;
    if (mv > 4) mv = 4;
    *mv_out = mv; *env_out = mv_env;
}
static int old_vs(int mv, int mv_env, int pds_fixed, double per_us, int tearing_notear)
{
    int vs = 0;
    const int auto_mv = rfom_movie_vsync_default(per_us, tearing_notear);
    const int fixed = pds_fixed && (mv < 0 || (mv == 0 && !mv_env));
    const int iv = fixed ? 1 : mv < 0 ? auto_mv : mv;
    if (mv || fixed) vs = iv;
    return vs;
}

static double s_per; static int s_calls;
static double fake_period(void) { s_calls++; return s_per; }

static int file_has(const char* text, const char* needle) { return strstr(text, needle) != NULL; }

int main(int argc, char** argv)
{
    const int expect_on = argc > 1 ? atoi(argv[1]) : 1;
    /* parse: every OLD spelling */
    const char* envs[] = { NULL, "", "0", "1", "2", "3", "4", "5", "9", "-1", "-7", "x", "1x" };
    const char* fpss[] = { NULL, "", "vrr", "VRR", "Vrr", "60", "orig", "vrrx" };
    for (unsigned i = 0; i < sizeof envs / sizeof *envs; i++)
        for (unsigned j = 0; j < sizeof fpss / sizeof *fpss; j++) {
            int a, ae, b, be;
            old_parse(envs[i], fpss[j], &a, &ae);
            b = r1_movie_mv_parse(envs[i], fpss[j], &be);
            CHECK(a == b && ae == be);
        }
    /* RFOM_DISPLAY_SYNC fixed = pds_parse_mode FIXED */
    CHECK(r1_movie_fixed_parse("fixed") && r1_movie_fixed_parse("VSync") && r1_movie_fixed_parse("ON") && r1_movie_fixed_parse("1"));
    CHECK(!r1_movie_fixed_parse(NULL) && !r1_movie_fixed_parse("") && !r1_movie_fixed_parse("auto") && !r1_movie_fixed_parse("vrr")
          && !r1_movie_fixed_parse("off") && !r1_movie_fixed_parse("0") && !r1_movie_fixed_parse("fixedx"));
    /* RFOM_PRESENT = OLD present_notear */
    CHECK(r1_movie_notear("notear") && r1_movie_notear("MAILBOX") && r1_movie_notear("Fifo"));
    CHECK(!r1_movie_notear(NULL) && !r1_movie_notear("") && !r1_movie_notear("tear") && !r1_movie_notear("immediate"));
    /* interval vs OLD over the decision space */
    const double hz[] = { 0.0, 50.0, 59.94, 60.0, 75.0, 90.0, 100.0, 119.88, 120.0, 144.0, 165.0, 170.0, 180.0,
                          200.0, 240.0, 280.0, 300.0, 360.0, 480.0, 500.0 };
    int n = 0, on60 = 0, off144 = 0;
    for (int mv = -1; mv <= 4; mv++)
        for (int me = 0; me < 2; me++)
            for (int fx = 0; fx < 2; fx++)
                for (unsigned h = 0; h < sizeof hz / sizeof *hz; h++)
                    for (int t = 0; t < 2; t++) {
                        const double per = hz[h] > 0.0 ? 1e6 / hz[h] : 0.0;
                        const int o = old_vs(mv, me, fx, per, t), c = r1_movie_interval(mv, me, fx, per, t);
                        CHECK(o == c); n++;
                        if (mv < 0 && !fx && t && hz[h] == 60.0) on60 += c == 1;
                        if (mv < 0 && !fx && t && hz[h] == 144.0) off144 += c == 0;
                    }
    CHECK(n == 6 * 2 * 2 * 20 * 2 && on60 == 2 && off144 == 2);
    /* the step under this run's environment */
    {
        r1_movie_vsync_state s = { 0 };
        s_per = 1e6 / 60.0; s_calls = 0;
        CHECK(r1_movie_vsync_step(&s, 1000, 0, 1, 1, fake_period) == expect_on);   /* 60 Hz movie */
        CHECK(r1_movie_vsync_step(&s, 1000, 0, 0, 1, fake_period) == 0);           /* gameplay */
        CHECK(r1_movie_vsync_step(&s, 1000, 1, 1, 1, fake_period) == 0);           /* RSX_VSYNC on: FIFO anyway */
        CHECK(r1_movie_vsync_step(&s, 1000, 0, 1, 0, fake_period) == expect_on);   /* no IMMEDIATE */
        s_per = 1e6 / 144.0;
        CHECK(r1_movie_vsync_step(&s, 1499, 0, 1, 1, fake_period) == expect_on && s_calls == 1);   /* cached 499 ms */
        CHECK(r1_movie_vsync_step(&s, 1500, 0, 1, 1, fake_period) == 0 && s_calls == 2);           /* 144 Hz: VRR */
        CHECK(r1_movie_vsync_step(&s, 1500, 0, 1, 0, fake_period) == expect_on);   /* 144 Hz, no tearing */
        s_per = 0.0;
        CHECK(r1_movie_vsync_step(&s, 2000, 0, 1, 1, fake_period) == expect_on);   /* unknown rate */
    }
    if (expect_on) {   /* forced / notear / fixed spellings in a fresh state */
        r1_movie_vsync_state s = { 0 };
        _putenv("RFOM_PRESENT=notear");
        s_per = 1e6 / 144.0;
        CHECK(r1_movie_vsync_step(&s, 10, 0, 1, 1, fake_period) == 1);
        _putenv("RFOM_PRESENT=");
        r1_movie_vsync_state f = { 0 };
        _putenv("RFOM_DISPLAY_SYNC=fixed");
        CHECK(r1_movie_vsync_step(&f, 10, 0, 1, 1, fake_period) == 1);
        _putenv("RFOM_DISPLAY_SYNC=");
        r1_movie_vsync_state v = { 0 };
        _putenv("RFOM_FPS=vrr");
        s_per = 1e6 / 60.0;
        CHECK(r1_movie_vsync_step(&v, 10, 0, 1, 1, fake_period) == 0);
        _putenv("RFOM_FPS=");
    }
    /* the hooks in the generated rsx_vulkan_encode.inc */
    if (argc > 2) {
        FILE* fp = fopen(argv[2], "rb");
        CHECK(fp != NULL);
        if (fp) {
            fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
            char* t = (char*)malloc((size_t)sz + 1);
            size_t got = fread(t, 1, (size_t)sz, fp); t[got] = 0; fclose(fp);
            for (char *r = t, *w = t;; r++) { if (*r != '\r') *w++ = *r; if (!*r) break; }
            {   /* later hooks (C5(c), prof, C5(b)) also go in before eng_submit */
                const char* d = strstr(t, "r1_movie_vsync.h\"\nstatic int s_r1_movie_fifo, s_r1_imm_ok = 1;\nstatic r1_movie_vsync_state s_r1_mvs;\n");
                const char* e = strstr(t, "static void eng_submit(");
                CHECK(d && e && d < e);
            }
            CHECK(file_has(t, "const int r1_mw = r1_movie_vsync_step(&s_r1_mvs, r1_movie_now_ms(), s_vsync, r1_movie_on_screen(),"));
            CHECK(file_has(t, "s_r1_movie_fifo = r1_mw;\n            vkDeviceWaitIdle(s_dev);\n            if (eng_swapchain_create() != 0)"));
            CHECK(file_has(t, "if (pms[r1_i] == VK_PRESENT_MODE_IMMEDIATE_KHR) s_r1_imm_ok = 1;\n    if (!s_vsync && !s_r1_movie_fifo"));   /* C8 adds && !s_r1_pds_fifo */
            const char* a = strstr(t, "r1_movie_vsync_step(&s_r1_mvs");
            const char* b = strstr(t, "vkAcquireNextImageKHR(s_dev, s_swap");
            CHECK(a && b && a < b);   /* the chain is rebuilt before this frame's acquire */
            free(t);
        }
    }
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_movie_vsync: %d OLD cases match, expect_on=%d\n", n, expect_on);
    return 0;
}
