/* D2: OLD's frame-time readout (rsx_d3d12_backend.c v132 ft_note_present 13474-13578 and the title bar
 * block 16238-16259) on the CE Vulkan present:
 *   - title bar, every second: "<title> | FPS: n | frame a ms, 1% low p ms, worst m ms" (OLD also showed
 *     the draw count and resolution, which CE doesn't keep). RSX_TITLE_STATS=0 = CE's plain title;
 *   - run.log, every 5 s with PORT_STATS_LOG=1 (or PORT_DIAG=1): "[present] 5 s: ..." with frames over
 *     20 / 33 / 50 ms;
 *   - RSX_FRAMETIME_CSV=1: logs/frametimes.csv, one line per present (seconds since start, frame ms);
 *   - RSX_STATS_SKIP_PAUSE (default 1): a frame spanning a focus / PC-menu pause is left out of the stats;
 *   - after 600 presents, "[overlay]" lists the non-Windows DLLs (whether RivaTuner's hook got in). */
#ifndef R1_FRAMETIME_H
#define R1_FRAMETIME_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned long long r1_ft_u64;

typedef struct {
    char title[128];                 /* OLD s_ft_title */
    float f1[4096]; unsigned n1;     /* the 1 s window */
    float f5[16384]; unsigned n5;    /* the 5 s window */
    double skip5;                    /* ms left out of the 5 s window */
    long long t_start, prev;         /* QPC */
    r1_ft_u64 t1, t5;                /* tick ms */
    unsigned n_pres;
    int skip_on, csv_on, init;
    long pgen;
    FILE* csv;
    r1_ft_u64 tt0, tframes;          /* the title bar's FPS (OLD s_tt0 / s_tframes) */
} r1_ft_state;

static int r1_ft_cmp(const void* a, const void* b)
{ const float x = *(const float*)a, y = *(const float*)b; return x < y ? -1 : x > y; }
/* avg, 99th-percentile frame time (the "1% low") and max of v[0..n) */
static void r1_ft_stats(const float* v, unsigned n, double* avg, double* p99, double* mx)
{
    static float tmp[16384];
    double sum = 0; float m = 0;
    if (n > 16384) n = 16384;
    for (unsigned i = 0; i < n; i++) { tmp[i] = v[i]; sum += v[i]; if (v[i] > m) m = v[i]; }
    qsort(tmp, n, sizeof(float), r1_ft_cmp);
    unsigned k = n ? (unsigned)((n - 1) * 0.99 + 0.5) : 0;
    *avg = n ? sum / n : 0; *p99 = n ? tmp[k] : 0; *mx = m;
}
static int r1_ft_skip_parse(const char* e) { return (e && e[0] == '0') ? 0 : 1; }
static int r1_ft_csv_parse(const char* e) { return e ? atoi(e) : 0; }
static int r1_ft_title_parse(const char* e) { return (e && e[0] == '0') ? 0 : 1; }
static int r1_ft_stats_parse(const char* e, const char* d) { return (e && atoi(e)) || (d && atoi(d)) ? 1 : 0; }

/* One present. now/fq = QPC, tk = GetTickCount64, gen/paused = g_ps3_host_pause_gen / rsx_focus_paused,
 * stats = PORT_STATS_LOG, log = run.log (stderr), csv_path = NULL: no file. Returns 1 when n_pres hits 600
 * (the overlay check is due). */
static int r1_ft_note(r1_ft_state* s, long long now, long long fq, r1_ft_u64 tk, long gen, long paused,
                      int stats, FILE* log, const char* csv_path)
{
    int overlay = 0;
    if (!s->init) {
        s->init = 1; s->t_start = now; s->prev = 0; s->skip_on = -1; s->csv_on = -1;
        s->t1 = s->t5 = 0; s->n_pres = 0;
    }
    if (++s->n_pres == 600) overlay = 1;
    if (s->prev) {
        const float d = (float)((double)(now - s->prev) * 1000.0 / (double)fq);
        if (s->skip_on < 0) { s->skip_on = r1_ft_skip_parse(getenv("RSX_STATS_SKIP_PAUSE")); s->pgen = gen; }
        const int skip = s->skip_on && (gen != s->pgen || paused);
        s->pgen = gen;
        if (skip) s->skip5 += d;
        if (!skip && s->n1 < 4096) s->f1[s->n1++] = d;
        if (!skip && s->n5 < 16384) s->f5[s->n5++] = d;
        if (s->csv_on < 0) {
            s->csv_on = r1_ft_csv_parse(getenv("RSX_FRAMETIME_CSV"));
            if (s->csv_on && csv_path) {
                s->csv = fopen(csv_path, "w");
                if (s->csv) fprintf(s->csv, "seconds,frame_ms\n");
            }
        }
        if (s->csv) {
            fprintf(s->csv, "%.3f,%.2f\n", (double)(now - s->t_start) / (double)fq, d);
            if ((s->n_pres & 63) == 0) fflush(s->csv);
        }
    }
    s->prev = now;
    if (!s->t1) s->t1 = s->t5 = tk;
    if (tk - s->t1 >= 1000 && s->n1) {
        double a, p, m; r1_ft_stats(s->f1, s->n1, &a, &p, &m);
        snprintf(s->title, sizeof s->title, " | frame %.1f ms, 1%% low %.1f ms, worst %.1f ms", a, p, m);
        s->n1 = 0; s->t1 = tk;
    }
    if (tk - s->t5 >= 5000 && s->n5 && !stats) { s->n5 = 0; s->t5 = tk; s->skip5 = 0; }
    else if (tk - s->t5 >= 5000 && s->n5) {
        double a, p, m; r1_ft_stats(s->f5, s->n5, &a, &p, &m);
        unsigned o20 = 0, o33 = 0, o50 = 0;
        for (unsigned i = 0; i < s->n5; i++) {
            if (s->f5[i] > 20.0f) o20++;
            if (s->f5[i] > 33.4f) o33++;
            if (s->f5[i] > 50.0f) o50++;
        }
        const double span = (double)(tk - s->t5) - s->skip5;
        fprintf(log, "[present] 5 s: %u frames, %.1f fps | frame avg %.2f ms, 1%% low %.2f ms (%.0f fps), worst %.2f ms | over 20 ms: %u, over 33 ms: %u, over 50 ms: %u\n",
                s->n5, s->n5 * 1000.0 / (span > 1.0 ? span : 1.0), a, p, p > 0 ? 1000.0 / p : 0.0, m, o20, o33, o50);
        s->n5 = 0; s->t5 = tk; s->skip5 = 0;
    }
    return overlay;
}

/* OLD's title block, after each present: 1 + the new title in out when a second has passed. */
static int r1_ft_title_tick(r1_ft_state* s, r1_ft_u64 tnow, const char* base, char* out, size_t outsz)
{
    s->tframes++;
    if (s->tt0 == 0) s->tt0 = tnow;
    if (tnow - s->tt0 < 1000) return 0;
    snprintf(out, outsz, "%s | FPS: %.2f%s", base, s->tframes * 1000.0 / (double)(tnow - s->tt0), s->title);
    s->tframes = 0; s->tt0 = tnow;
    return 1;
}

#ifndef R1_FT_NO_HOST
#ifdef _WIN32
/* project/main.cpp / sys_ppu_thread.c (the game exe); defaults when the engine links without them */
extern volatile long g_ps3_host_pause_gen;
extern volatile long rsx_focus_paused;
volatile long r1ft_pause_gen_default;
volatile long r1ft_focus_paused_default;
#pragma comment(linker, "/alternatename:g_ps3_host_pause_gen=r1ft_pause_gen_default")
#pragma comment(linker, "/alternatename:rsx_focus_paused=r1ft_focus_paused_default")

static void r1_ft_overlay_check(void)
{
    typedef BOOL (WINAPI *enum_t)(HANDLE, HMODULE*, DWORD, LPDWORD);
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    enum_t en = k32 ? (enum_t)(void*)GetProcAddress(k32, "K32EnumProcessModules") : NULL;
    fprintf(stderr, "[overlay] RivaTuner hook DLL (RTSSHooks64.dll): %s\n",
            GetModuleHandleA("RTSSHooks64.dll") ? "LOADED" : "not loaded");
    if (!en) return;
    static HMODULE mods[1024]; DWORD need = 0;
    if (!en(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    unsigned n = need / sizeof(HMODULE); if (n > 1024) n = 1024;
    for (unsigned i = 0; i < n; i++) {
        char path[MAX_PATH]; path[0] = 0;
        GetModuleFileNameA(mods[i], path, sizeof path);
        char low[MAX_PATH]; size_t j = 0;
        for (; path[j] && j < sizeof low - 1; j++) low[j] = (char)((path[j] >= 'A' && path[j] <= 'Z') ? path[j] + 32 : path[j]);
        low[j] = 0;
        if (strstr(low, "\\windows\\")) continue;
        fprintf(stderr, "[overlay]   module %s\n", path);
    }
    fflush(stderr);
}

static r1_ft_state s_r1_ft;
/* After each vkQueuePresentKHR (the render thread). */
static void r1_ft_present(HWND hwnd)
{
    static LARGE_INTEGER fq;
    static int stats = -1, title_on = -1;
    static char base[128];
    if (stats < 0) {
        QueryPerformanceFrequency(&fq);
        stats = r1_ft_stats_parse(getenv("PORT_STATS_LOG"), getenv("PORT_DIAG"));
        title_on = r1_ft_title_parse(getenv("RSX_TITLE_STATS"));
    }
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    const r1_ft_u64 tk = GetTickCount64();
    if (r1_ft_note(&s_r1_ft, now.QuadPart, fq.QuadPart, tk, g_ps3_host_pause_gen, rsx_focus_paused,
                   stats, stderr, "logs/frametimes.csv"))
        r1_ft_overlay_check();
    if (!title_on || !hwnd) return;
    if (!base[0]) {   /* the title as set (the shader preload restores it before the first present) */
        if (!GetWindowTextA(hwnd, base, sizeof base)) strcpy(base, "Resistance");
    }
    char tb[400];
    if (!r1_ft_title_tick(&s_r1_ft, tk, base, tb, sizeof tb)) return;
    if (GetWindowThreadProcessId(hwnd, NULL) == GetCurrentThreadId()) SetWindowTextA(hwnd, tb);
    else SendMessageTimeoutA(hwnd, WM_SETTEXT, 0, (LPARAM)tb, SMTO_ABORTIFHUNG, 20, NULL);
}
#endif
#endif
#endif
