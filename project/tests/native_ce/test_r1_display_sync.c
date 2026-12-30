/* C8: OLD RFOM_DISPLAY_SYNC fixed-refresh pacing (pacing_apply) on the CE Vulkan present (r1_display_sync.h). */
#define R1_PDS_NO_HOST
#include "r1_display_sync.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 0.001)

static r1_pds_in game(double hz, double target)
{
    r1_pds_in in; memset(&in, 0, sizeof in);
    in.fixed = 1; in.hz = hz; in.gen = 1; in.target = target; in.live = 1; in.mv = -1;
    return in;
}
/* a fresh state, one present: returns the FIFO answer, *pace the limit set */
static int first(r1_pds_state* s, r1_pds_in in, int vsync, double* pace)
{
    memset(s, 0, sizeof *s);
    return r1_pds_apply(s, &in, vsync, 0, pace);
}
static int file_has(const char* t, const char* n) { return strstr(t, n) != NULL; }

int main(int argc, char** argv)
{
    r1_pds_state s; double pace; r1_pds_in in;
    _putenv("PORT_PACING_ADAPT="); _putenv("PORT_PACING_REFRESH_TOL=");

    /* not fixed: auto still measuring -> v-sync (FIFO; RSX_VSYNC on: FIFO anyway), no limit change */
    in = game(144, 60); in.fixed = 0; in.provisional = 1;
    CHECK(first(&s, in, 0, &pace) == 1 && pace == -1.0 && !s.cur);
    CHECK(first(&s, in, 1, &pace) == 0);
    in.provisional = 0;   /* VRR / off: presents as set */
    CHECK(first(&s, in, 0, &pace) == 0 && pace == -1.0);

    /* the plans (target 60 -> max 75): k >= 2 is FIFO + the exact rate phase-locked; k = 1 a hair faster */
    struct { double hz, target, pace; int pll; } P[] = {
        { 165, 60, 55.0, 1 }, { 144, 60, 72.0, 1 }, { 120, 60, 60.0, 1 }, { 240, 60, 60.0, 1 },
        { 360, 60, 72.0, 1 }, { 60, 60, 60.0 * 1.003, 0 }, { 75, 60, 75.0 * 1.003, 0 },
        { 144, 30, 30.0, 0 },   /* uneven: 144 / 5 = 28.8 slower than the setting -> 30 itself, nothing to lock to */
        { 165, 30, 30.0, 0 }, { 120, 30, 30.0, 1 }, { 144, 120, 72.0, 1 }, { 240, 120, 120.0, 1 },
        { 144, 0, 144.0 * 1.003, 0 },   /* uncapped: every refresh */
    };
    for (int i = 0; i < (int)(sizeof P / sizeof P[0]); i++) {
        const int f = first(&s, game(P[i].hz, P[i].target), 0, &pace);
        if (!(f == 1 && NEAR(pace, P[i].pace) && s.pll == P[i].pll && s.cp.sync == 1))
            fprintf(stderr, "plan %d: %.0f Hz %.0f fps -> fifo %d pace %.4f pll %d sync %d\n", i, P[i].hz, P[i].target, f, pace, s.pll, s.cp.sync);
        CHECK(f == 1 && NEAR(pace, P[i].pace) && s.pll == P[i].pll && s.cp.sync == 1);
        CHECK(first(&s, game(P[i].hz, P[i].target), 1, &pace) == 0 && NEAR(pace, P[i].pace));   /* RSX_VSYNC on: FIFO already */
    }
    /* the same plan again: the limit isn't set again; a new measurement (gen) with the same plan: not either */
    first(&s, game(165, 60), 0, &pace);
    in = game(165, 60);
    CHECK(r1_pds_apply(&s, &in, 0, 0, &pace) == 1 && pace == -1.0);
    in.gen = 2; in.hz = 165.02;
    CHECK(r1_pds_apply(&s, &in, 0, 0, &pace) == 1 && pace == -1.0);
    in.gen = 3; in.hz = 144;   /* another screen */
    CHECK(r1_pds_apply(&s, &in, 0, 0, &pace) == 1 && NEAR(pace, 72.0));
    /* the verdict turns to VRR: the limit back to RFOM_FPS, presents as set */
    in.fixed = 0;
    CHECK(r1_pds_apply(&s, &in, 0, 0, &pace) == 0 && pace == 0.0 && !s.cur && !s.pll);
    CHECK(r1_pds_apply(&s, &in, 0, 0, &pace) == 0 && pace == -1.0);

    /* RFOM_FPS=orig: never paced; limiter not running (front end, loading): FIFO, no plan; no refresh: nothing */
    CHECK(first(&s, game(144, -1), 0, &pace) == 0 && pace == -1.0 && !s.cur);
    in = game(144, 60); in.live = 0;
    CHECK(first(&s, in, 0, &pace) == 1 && pace == -1.0 && !s.cur);
    CHECK(first(&s, in, 1, &pace) == 0);
    CHECK(first(&s, game(0, 60), 0, &pace) == 0 && pace == -1.0 && !s.cur);
    CHECK(first(&s, game(1, 60), 0, &pace) == 0 && !s.cur);

    /* movies: OLD's movie path (a fixed refresh -> v-sync unless RFOM_MOVIE_VSYNC says otherwise); the plan stays */
    first(&s, game(165, 60), 0, &pace);
    in = game(165, 60);
    CHECK(r1_pds_apply(&s, &in, 0, 1, &pace) == 1 && pace == -1.0 && s.cur && s.movie);
    in.mv = 0; in.mv_env = 1;   /* RFOM_MOVIE_VSYNC=0 */
    CHECK(r1_pds_apply(&s, &in, 0, 1, &pace) == 0);
    in.mv = 0; in.mv_env = 0;   /* RFOM_FPS=vrr */
    CHECK(r1_pds_apply(&s, &in, 0, 1, &pace) == 1);
    in.mv = 2; CHECK(r1_pds_apply(&s, &in, 0, 1, &pace) == 0);   /* forced interval: C5 decides */
    in.mv = -1; in.fixed = 0; CHECK(r1_pds_apply(&s, &in, 0, 1, &pace) == 0 && s.cur);   /* VRR: movies as set */
    in = game(165, 60);
    CHECK(r1_pds_apply(&s, &in, 0, 0, &pace) == 1 && pace == -1.0 && !s.movie);

    /* adapt: 144 Hz / 72 fps missed (20 ms frames) for 2 s -> one step slower (k 3 = 48); a scripted hold doesn't */
    for (int hold = 0; hold < 2; hold++) {
        in = game(144, 60);
        first(&s, in, 0, &pace);
        double got = -1.0;
        for (int i = 1; i <= 120; i++) {
            in.now_ms = 1000.0 + i * 20.0; in.hold = hold;
            r1_pds_apply(&s, &in, 0, 0, &pace);
            if (pace >= 0.0) got = pace;
        }
        if (hold) CHECK(got == -1.0 && s.cp.k == 2);
        else CHECK(NEAR(got, 48.0) && s.cp.k == 3 && s.pll && s.ad.extra == 1);
    }
    /* still too slow at 48 (40 ms frames): 36 (k 4), and no further (144 / 5 = 28.8 is below 30) */
    in = game(144, 60); first(&s, in, 0, &pace);
    for (int i = 1; i <= 500; i++) { in.now_ms = 1000.0 + i * 40.0; r1_pds_apply(&s, &in, 0, 0, &pace); }
    CHECK(s.cp.k == 4 && s.ad.extra == 2 && NEAR(s.cp.real, 36.0));
    /* the limiter stops (loading): the miss window starts again when it runs again */
    in = game(144, 60); first(&s, in, 0, &pace);
    for (int i = 1; i <= 75; i++) { in.now_ms = 1000.0 + i * 20.0; r1_pds_apply(&s, &in, 0, 0, &pace); CHECK(pace == -1.0); }
    in.live = 0; in.now_ms += 20.0; r1_pds_apply(&s, &in, 0, 0, &pace); in.live = 1;
    for (int i = 1; i <= 40; i++) { in.now_ms += 20.0; r1_pds_apply(&s, &in, 0, 0, &pace); CHECK(pace == -1.0); }
    CHECK(s.cp.k == 2);
    /* on time (13.9 ms) it holds 72 */
    in = game(144, 60); first(&s, in, 0, &pace);
    for (int i = 1; i <= 300; i++) { in.now_ms = 1000.0 + i * (1000.0 / 72.0); r1_pds_apply(&s, &in, 0, 0, &pace); CHECK(pace == -1.0); }
    /* PORT_PACING_ADAPT=0: never steps slower */
    _putenv("PORT_PACING_ADAPT=0");
    in = game(144, 60); first(&s, in, 0, &pace);
    for (int i = 1; i <= 120; i++) { in.now_ms = 1000.0 + i * 20.0; r1_pds_apply(&s, &in, 0, 0, &pace); CHECK(pace == -1.0); }
    CHECK(s.cp.k == 2 && !s.ad.enabled);
    _putenv("PORT_PACING_ADAPT=");

    /* the hooks in the generated rsx_vulkan_encode.inc */
    if (argc > 1) {
        FILE* fp = fopen(argv[1], "rb");
        CHECK(fp != NULL);
        if (fp) {
            fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
            char* t = (char*)malloc((size_t)sz + 1);
            size_t n = fread(t, 1, (size_t)sz, fp); t[n] = 0; fclose(fp);
            for (char *r = t, *w = t;; r++) { if (*r != '\r') *w++ = *r; if (!*r) break; }
            CHECK(file_has(t, "/r1_display_sync.h\"\nstatic int s_r1_pds_fifo;"));
            CHECK(file_has(t, "const int r1_pf = r1_pds_present(s_vsync, !s_vsync && r1_movie_on_screen(), s_hwnd);"));
            CHECK(file_has(t, "const int r1_old = s_r1_movie_fifo || s_r1_pds_fifo;\n        s_r1_pds_fifo = r1_pf;\n"
                              "        if ((r1_mw || r1_pf) == r1_old) s_r1_movie_fifo = r1_mw;"));
            CHECK(file_has(t, "if ((r1_mw || r1_pf) != r1_old) {\n            s_r1_movie_fifo = r1_mw;\n            vkDeviceWaitIdle(s_dev);\n"
                              "            if (eng_swapchain_create() != 0)"));
            CHECK(!file_has(t, "if (r1_mw != s_r1_movie_fifo)"));
            CHECK(file_has(t, "    if (!s_vsync && !s_r1_movie_fifo && !s_r1_pds_fifo) {"));
            CHECK(file_has(t, "const VkResult pr = vkQueuePresentKHR(s_queue, &pi);\n        r1_pds_after_present();"));
            const char* a = strstr(t, "r1_pds_present(");
            const char* b = strstr(t, "vkAcquireNextImageKHR(s_dev, s_swap");
            CHECK(a && b && a < b);
            free(t);
        }
    }
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_display_sync: OLD pacing_apply cases match\n");
    return 0;
}
