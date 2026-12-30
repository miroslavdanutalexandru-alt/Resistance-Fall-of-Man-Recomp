/* D2: OLD's frame-time readout (ft_note_present + the title block) on the CE Vulkan present (r1_frametime.h).
 * argv: [1] generated rsx_vulkan_encode.inc, [2] OLD rsx_d3d12_backend.c */
#define R1_FT_NO_HOST
#include <math.h>
#include "r1_frametime.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 0.001)

static char* slurp(const char* path)
{
    FILE* fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    char* t = (char*)malloc((size_t)sz + 1);
    size_t n = fread(t, 1, (size_t)sz, fp); t[n] = 0; fclose(fp);
    for (char *r = t, *w = t;; r++) { if (*r != '\r') *w++ = *r; if (!*r) break; }
    return t;
}
static int count_lines(const char* t, const char* needle)
{
    int c = 0;
    for (const char* p = t; (p = strstr(p, needle)) != NULL; p++) c++;
    return c;
}

/* frames of ms each (QPC in microseconds, tick in ms), starting at *t_us */
static FILE* g_log;
static int run(r1_ft_state* s, int frames, double ms, double* t_us, int stats, long gen, long paused, const char* csv)
{
    int ov = 0;
    for (int i = 0; i < frames; i++) {
        *t_us += ms * 1000.0;
        ov += r1_ft_note(s, (long long)*t_us, 1000000, (r1_ft_u64)(*t_us / 1000.0), gen, paused, stats, g_log, csv);
    }
    return ov;
}

int main(int argc, char** argv)
{
    _putenv("RSX_STATS_SKIP_PAUSE="); _putenv("RSX_FRAMETIME_CSV=");
    static r1_ft_state s;
    double avg, p99, mx;

    /* OLD ft_stats: avg, the 99th percentile at round((n - 1) * 0.99), max */
    float v[100];
    for (int i = 0; i < 100; i++) v[i] = (float)(100 - i);
    r1_ft_stats(v, 100, &avg, &p99, &mx);
    CHECK(NEAR(avg, 50.5) && NEAR(p99, 99.0) && NEAR(mx, 100.0));
    r1_ft_stats(v, 10, &avg, &p99, &mx);   /* 100..91: k = round(8.91) = 9 -> the slowest */
    CHECK(NEAR(avg, 95.5) && NEAR(p99, 100.0) && NEAR(mx, 100.0));
    r1_ft_stats(v, 0, &avg, &p99, &mx);
    CHECK(avg == 0 && p99 == 0 && mx == 0);

    /* parses */
    CHECK(r1_ft_skip_parse(NULL) == 1 && r1_ft_skip_parse("1") == 1 && r1_ft_skip_parse("0") == 0 && r1_ft_skip_parse("") == 1);
    CHECK(r1_ft_csv_parse(NULL) == 0 && r1_ft_csv_parse("1") == 1 && r1_ft_csv_parse("0") == 0 && r1_ft_csv_parse("x") == 0);
    CHECK(r1_ft_title_parse(NULL) == 1 && r1_ft_title_parse("0") == 0 && r1_ft_title_parse("1") == 1);
    CHECK(r1_ft_stats_parse(NULL, NULL) == 0 && r1_ft_stats_parse("1", NULL) == 1 && r1_ft_stats_parse(NULL, "1") == 1
          && r1_ft_stats_parse("0", "0") == 0 && r1_ft_stats_parse("0", "2") == 1);

    char logp[] = "r1_ft_log.txt", csvp[] = "r1_ft_csv.txt";
    remove(csvp);
    g_log = fopen(logp, "w+");
    CHECK(g_log != NULL);
    if (!g_log) return 1;

    /* 60 fps with stats off: the title after a second, no "[present]" line, no csv (off by default), overlay at 600 */
    memset(&s, 0, sizeof s);
    double t = 1e6;
    int ov = run(&s, 61, 1000.0 / 60.0, &t, 0, 0, 0, csvp);
    CHECK(strcmp(s.title, " | frame 16.7 ms, 1% low 16.7 ms, worst 16.7 ms") == 0);
    ov += run(&s, 600, 1000.0 / 60.0, &t, 0, 0, 0, csvp);
    CHECK(ov == 1 && s.n_pres == 661);
    fflush(g_log); CHECK(ftell(g_log) == 0);
    FILE* c = fopen(csvp, "r"); CHECK(c == NULL); if (c) fclose(c);

    /* stats on: 5 s, a 25, a 40 and a 60 ms frame among 16 ms ones */
    memset(&s, 0, sizeof s); t = 1e6;
    run(&s, 1, 16.0, &t, 1, 0, 0, NULL);
    run(&s, 100, 16.0, &t, 1, 0, 0, NULL);
    run(&s, 1, 25.0, &t, 1, 0, 0, NULL);
    run(&s, 1, 40.0, &t, 1, 0, 0, NULL);
    run(&s, 1, 60.0, &t, 1, 0, 0, NULL);
    run(&s, 200, 16.0, &t, 1, 0, 0, NULL);
    fflush(g_log); long at = ftell(g_log);
    CHECK(at == 0);   /* not 5 s yet */
    run(&s, 4, 16.0, &t, 1, 0, 0, NULL);
    fflush(g_log); CHECK(ftell(g_log) == 0);   /* tick 6005 */
    run(&s, 1, 16.0, &t, 1, 0, 0, NULL);       /* tick 6021 */
    fflush(g_log); fseek(g_log, 0, SEEK_SET);
    char line[512] = {0}; if (!fgets(line, sizeof line, g_log)) line[0] = 0;
    /* first present at tick 1016; the 5 s window closes at the first tick >= 6016 */
    CHECK(strstr(line, "[present] 5 s: ") == line);
    CHECK(strstr(line, "over 20 ms: 3, over 33 ms: 2, over 50 ms: 1\n") != NULL);
    CHECK(strstr(line, "worst 60.00 ms") != NULL);
    CHECK(strstr(line, "[present] 5 s: 308 frames, ") == line);
    CHECK(strstr(line, "1% low 16.00 ms (") != NULL);   /* k = round(307 * 0.99) = 304 of 308 */
    CHECK(s.n5 == 0 && s.t5 == 6021);
    fseek(g_log, 0, SEEK_END);

    /* a frame spanning a pause (gen bumped) or while paused: left out, its time off the fps span */
    memset(&s, 0, sizeof s); t = 1e6;
    run(&s, 1, 20.0, &t, 1, 0, 0, NULL);
    run(&s, 10, 20.0, &t, 1, 0, 0, NULL);
    CHECK(s.n1 == 10 && s.n5 == 10);
    run(&s, 1, 3000.0, &t, 1, 1, 0, NULL);   /* gen 0 -> 1 */
    CHECK(s.n5 == 10 && NEAR(s.skip5, 3000.0));
    run(&s, 1, 20.0, &t, 1, 1, 1, NULL);     /* still paused */
    CHECK(s.n5 == 10 && NEAR(s.skip5, 3020.0));
    run(&s, 1, 20.0, &t, 1, 1, 0, NULL);     /* resumed, same gen */
    CHECK(s.n5 == 11);
    long before = ftell(g_log);
    run(&s, 100, 20.0, &t, 1, 1, 0, NULL);
    fflush(g_log); fseek(g_log, before, SEEK_SET);
    line[0] = 0; if (!fgets(line, sizeof line, g_log)) line[0] = 0;
    CHECK(strstr(line, "worst 20.00 ms") != NULL);
    CHECK(strstr(line, "[present] 5 s: 99 frames, 50.0 fps |") == line);   /* the pause isn't in the span */
    fseek(g_log, 0, SEEK_END);
    _putenv("RSX_STATS_SKIP_PAUSE=0");   /* counted */
    memset(&s, 0, sizeof s); t = 1e6;
    run(&s, 2, 20.0, &t, 1, 0, 0, NULL);
    run(&s, 1, 3000.0, &t, 1, 1, 1, NULL);
    CHECK(s.n5 == 2 && s.skip5 == 0.0);
    _putenv("RSX_STATS_SKIP_PAUSE=");

    /* RSX_FRAMETIME_CSV=1: header + one line per present after the first */
    _putenv("RSX_FRAMETIME_CSV=1");
    memset(&s, 0, sizeof s); t = 1e6;
    run(&s, 5, 16.0, &t, 0, 0, 0, csvp);
    if (s.csv) { fclose(s.csv); s.csv = NULL; }
    char* ct = slurp(csvp);
    CHECK(ct && strcmp(ct, "seconds,frame_ms\n0.016,16.00\n0.032,16.00\n0.048,16.00\n0.064,16.00\n") == 0);
    if (ct && strcmp(ct, "seconds,frame_ms\n0.016,16.00\n0.032,16.00\n0.048,16.00\n0.064,16.00\n")) fprintf(stderr, "csv:\n%s", ct);
    free(ct);
    _putenv("RSX_FRAMETIME_CSV=");
    remove(csvp);

    /* the title block: FPS over the elapsed second */
    memset(&s, 0, sizeof s);
    strcpy(s.title, " | frame 16.7 ms, 1% low 16.7 ms, worst 16.7 ms");
    char tb[400];
    CHECK(r1_ft_title_tick(&s, 5000, "Resistance", tb, sizeof tb) == 0);
    for (int i = 1; i < 60; i++) CHECK(r1_ft_title_tick(&s, 5000 + (r1_ft_u64)i * 16, "Resistance", tb, sizeof tb) == 0);
    CHECK(r1_ft_title_tick(&s, 6000, "Resistance", tb, sizeof tb) == 1);
    CHECK(strcmp(tb, "Resistance | FPS: 61.00 | frame 16.7 ms, 1% low 16.7 ms, worst 16.7 ms") == 0);
    CHECK(s.tframes == 0 && s.tt0 == 6000);
    fclose(g_log); remove(logp);

    /* the hook in the generated rsx_vulkan_encode.inc */
    if (argc > 1) {
        char* e = slurp(argv[1]);
        CHECK(e != NULL);
        if (e) {
            CHECK(strstr(e, "/r1_frametime.h\"\n") != NULL);
            CHECK(strstr(e, "const VkResult pr = vkQueuePresentKHR(s_queue, &pi);\n        r1_pds_after_present();   /* C8 */\n"
                            "        r1_ft_present(s_hwnd);   /* D2 */\n") != NULL);
            const char* inc = strstr(e, "/r1_frametime.h\"");
            const char* use = strstr(e, "r1_ft_present(s_hwnd)");
            CHECK(inc && use && inc < use);
            free(e);
        }
    }
    /* OLD's source: the formats and switches ported */
    if (argc > 2) {
        char* o = slurp(argv[2]);
        CHECK(o != NULL);
        if (o) {
            CHECK(strstr(o, "unsigned k = n ? (unsigned)((n - 1) * 0.99 + 0.5) : 0;") != NULL);
            CHECK(strstr(o, "\" | frame %.1f ms, 1%% low %.1f ms, worst %.1f ms\"") != NULL);
            CHECK(strstr(o, "\"[present] 5 s: %u frames, %.1f fps | frame avg %.2f ms, 1%% low %.2f ms (%.0f fps), worst %.2f ms | over 20 ms: %u, over 33 ms: %u, over 50 ms: %u%c\"") != NULL);
            CHECK(strstr(o, "const char* e = getenv(\"RSX_FRAMETIME_CSV\"); csv_on = e ? atoi(e) : 0;") != NULL);
            CHECK(strstr(o, "skip_on = (e && e[0] == '0') ? 0 : 1;") != NULL);
            CHECK(strstr(o, "if (s_ft_5s[i] > 33.4f) o33++;") != NULL);
            CHECK(strstr(o, "if (++n_pres == 600) ft_overlay_check();") != NULL);
            CHECK(strstr(o, "\"%s | FPS: %.2f%s | draws: %u | %s\"") != NULL);
            free(o);
        }
    }
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_frametime: OLD ft_note_present / title cases match\n");
    return 0;
}
