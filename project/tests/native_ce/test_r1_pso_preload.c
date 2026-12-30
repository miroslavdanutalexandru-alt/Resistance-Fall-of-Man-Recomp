/* P1 test: OLD's shader precompile before play (r1_pso_preload.h).
 *   argv[1] = generated rsx_vulkan_pipeline_list.inc, argv[2] = generated rsx_vulkan_encode.inc,
 *   argv[3] = OLD rsx_d3d12_backend.c
 * Parse parity with OLD (switch words, threads, budget), the pumping wait on a real window with fake workers
 * (responsive, skip keys/click swallowed, other keys dispatched, budget, closed window, WM_QUIT kept, progress
 * title shown and restored, priorities lowered, quit on prewarm off), worker priority, hook pins. */
#include "r1_pso_preload.h"
#include <string.h>

static int s_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); s_fail = 1; } } while (0)

static void env(const char* k, const char* v) { _putenv_s(k, v ? v : ""); }
static void env_clear(void)
{
    static const char* const k[] = { "RSX_PSO_PRECOMPILE", "PORT_SHADER_PRELOAD", "PS3RECOMP_PSO_WAIT", "RSX_PSO_PRECOMPILE_THREADS",
                                     "PORT_SHADER_PRELOAD_BUDGET", "RSX_PSO_PRECOMPILE_BUDGET" };
    for (int i = 0; i < 6; i++) env(k[i], NULL);
}

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "FAIL cannot open %s\n", path); s_fail = 1; return NULL; }
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    const size_t r = fread(b, 1, (size_t)n, f); b[r] = 0; fclose(f);
    return b;
}
static int count(const char* s, const char* needle)
{
    int c = 0;
    for (const char* p = s; (p = strstr(p, needle)) != NULL; p += strlen(needle)) c++;
    return c;
}

/* ---- the window and the fake workers ---- */
static HWND s_win;
static volatile LONG s_keys_seen, s_skip_keys_seen, s_clicks_seen, s_post_quit = 1;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_KEYDOWN) {
        if (wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_RETURN) InterlockedIncrement(&s_skip_keys_seen);
        else InterlockedIncrement(&s_keys_seen);
        return 0;
    }
    if (m == WM_LBUTTONDOWN) { InterlockedIncrement(&s_clicks_seen); return 0; }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { if (s_post_quit) PostQuitMessage(7); return 0; }
    return DefWindowProcA(h, m, wp, lp);
}
static HWND make_window(void)
{
    WNDCLASSA wc; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "r1_pso_test";
    RegisterClassA(&wc);
    return CreateWindowA("r1_pso_test", "RFoM", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL, wc.hInstance, NULL);
}

static volatile LONG s_done, s_quit, s_boot, s_hold, s_items, s_prio_seen;
static DWORD WINAPI worker(LPVOID a)
{
    (void)a;
    r1_pso_worker_priority(&s_boot);
    InterlockedExchange(&s_prio_seen, GetThreadPriority(GetCurrentThread()));
    for (;;) {
        if (s_quit) break;
        if (s_hold) { Sleep(2); continue; }
        if (InterlockedIncrement(&s_items) > 10) break;
        Sleep(5);
        InterlockedIncrement(&s_done);
    }
    return 0;
}
static HANDLE s_th[2];
static void start_workers(int hold)
{
    s_done = s_quit = s_items = 0; s_hold = hold; s_boot = 1;
    for (int i = 0; i < 2; i++) s_th[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
}
static void end_workers(void)
{
    s_hold = 0;
    WaitForMultipleObjects(2, s_th, TRUE, 5000);
    for (int i = 0; i < 2; i++) CloseHandle(s_th[i]);
}

/* The driver: what a player (or Windows) does while the wait runs. */
typedef struct { int action; UINT msg; WPARAM wp; volatile int* closed; int responsive; char title[256]; } Drive;
static DWORD WINAPI driver(LPVOID a)
{
    Drive* d = (Drive*)a;
    Sleep(150);
    DWORD_PTR r = 0;
    d->responsive = SendMessageTimeoutA(s_win, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &r) != 0;
    char t[256] = "";
    SendMessageTimeoutA(s_win, WM_GETTEXT, sizeof t, (LPARAM)t, SMTO_ABORTIFHUNG, 1000, &r);
    strcpy(d->title, t);
    if (d->action == 1) {   /* a key that is not a skip key, then the skip message */
        PostMessageA(s_win, WM_KEYDOWN, 'A', 0);
        Sleep(150);
        PostMessageA(s_win, d->msg, d->wp, 0);
    } else if (d->action == 2) {
        *d->closed = 1;
    } else if (d->action == 3) {
        PostMessageA(s_win, WM_CLOSE, 0, 0);
    }
    return 0;
}
static int run_wait(Drive* d, int prewarm, volatile int* closed, DWORD* ms)
{
    HANDLE dt = CreateThread(NULL, 0, driver, d, 0, NULL);
    const ULONGLONG t0 = GetTickCount64();
    const int res = r1_pso_wait(s_th, 2, s_win, &s_done, 10, &s_boot, &s_quit, closed, prewarm);
    *ms = (DWORD)(GetTickCount64() - t0);
    WaitForSingleObject(dt, 5000); CloseHandle(dt);
    return res;
}
static void title_is(const char* want)
{
    char t[256] = ""; GetWindowTextA(s_win, t, sizeof t);
    CHECK(!strcmp(t, want));
}

int main(int argc, char** argv)
{
    if (argc < 4) { fprintf(stderr, "usage: list.inc encode.inc old_backend.c\n"); return 2; }

    /* ---- OLD's switches ---- */
    char* old = slurp(argv[3]);
    if (old) {
        CHECK(strstr(old, "int on = (v && *v) ? port_native_parse_bool(v, atoi(v) != 0) : port_native_parse_bool(getenv(\"PORT_SHADER_PRELOAD\"), 1);"));
        CHECK(strstr(old, "if (n < 1) { SYSTEM_INFO si; GetSystemInfo(&si); n = (int)si.dwNumberOfProcessors - 1; }"));
        CHECK(strstr(old, "if (n < 1) n = 1; if (n > 64) n = 64;"));
        CHECK(strstr(old, "if ((u32)n > s_psow_nrec) n = (int)s_psow_nrec;"));
        CHECK(strstr(old, "{ \"PORT_SHADER_PRELOAD_BUDGET\", \"RSX_PSO_PRECOMPILE_BUDGET\" }"));
        CHECK(strstr(old, "budget_s = v < 0 ? 0 : v;"));
        CHECK(strstr(old, "(m.message == WM_KEYDOWN && (m.wParam == VK_ESCAPE || m.wParam == VK_SPACE || m.wParam == VK_RETURN))"));
        CHECK(strstr(old, "Sleep(15);"));
    }
    env_clear();
    CHECK(r1_pso_preload_on() == 1);
    static const struct { const char *pre, *port, *wait; int want; } on_cases[] = {
        { NULL, "0", NULL, 0 }, { NULL, " Off ", NULL, 0 }, { NULL, "no", NULL, 0 }, { NULL, "FALSE", NULL, 0 },
        { NULL, "1", NULL, 1 }, { NULL, " yes", NULL, 1 }, { NULL, "2", NULL, 1 }, { NULL, "abc", NULL, 1 },
        { "0", "1", NULL, 0 }, { "off", "1", NULL, 0 }, { "2", "0", NULL, 1 }, { "abc", "1", NULL, 0 }, { "on", "0", NULL, 1 },
        { NULL, NULL, "0", 0 }, { NULL, NULL, "1", 1 }, { NULL, "1", "0", 1 }, { NULL, "0", "1", 0 }, { NULL, "x", "0", 0 },
        { "1", NULL, "0", 1 }, { "", "0", NULL, 0 }, { NULL, "", NULL, 1 },
    };
    for (size_t i = 0; i < sizeof on_cases / sizeof on_cases[0]; i++) {
        env_clear(); env("RSX_PSO_PRECOMPILE", on_cases[i].pre); env("PORT_SHADER_PRELOAD", on_cases[i].port);
        env("PS3RECOMP_PSO_WAIT", on_cases[i].wait);
        if (r1_pso_preload_on() != on_cases[i].want) { fprintf(stderr, "FAIL on case %zu\n", i); s_fail = 1; }
    }
    env_clear();
    CHECK(r1_pso_threads(16, 5000) == 15); CHECK(r1_pso_threads(1, 5000) == 1); CHECK(r1_pso_threads(0, 5000) == 1);
    CHECK(r1_pso_threads(16, 3) == 3); CHECK(r1_pso_threads(128, 5000) == 64);
    env("RSX_PSO_PRECOMPILE_THREADS", "100"); CHECK(r1_pso_threads(16, 5000) == 64);
    env("RSX_PSO_PRECOMPILE_THREADS", "64"); CHECK(r1_pso_threads(16, 5000) == 64);
    env("RSX_PSO_PRECOMPILE_THREADS", "4"); CHECK(r1_pso_threads(16, 5000) == 4); CHECK(r1_pso_threads(16, 2) == 2);
    env("RSX_PSO_PRECOMPILE_THREADS", "0"); CHECK(r1_pso_threads(16, 5000) == 15);
    env("RSX_PSO_PRECOMPILE_THREADS", "-5"); CHECK(r1_pso_threads(8, 5000) == 7);
    env("RSX_PSO_PRECOMPILE_THREADS", "x"); CHECK(r1_pso_threads(8, 5000) == 7);
    env_clear();
    CHECK(r1_pso_budget_s() == 0);
    env("RSX_PSO_PRECOMPILE_BUDGET", "7"); CHECK(r1_pso_budget_s() == 7);
    env("PORT_SHADER_PRELOAD_BUDGET", "abc"); CHECK(r1_pso_budget_s() == 7);
    env("PORT_SHADER_PRELOAD_BUDGET", "5"); CHECK(r1_pso_budget_s() == 5);
    env("PORT_SHADER_PRELOAD_BUDGET", "12x"); CHECK(r1_pso_budget_s() == 12);
    env("PORT_SHADER_PRELOAD_BUDGET", "-3"); CHECK(r1_pso_budget_s() == 0);
    env("PORT_SHADER_PRELOAD_BUDGET", "0"); CHECK(r1_pso_budget_s() == 0);
    env_clear();

    /* ---- worker priority ---- */
    s_boot = 1; s_hold = 0; s_quit = 1;
    HANDLE w = CreateThread(NULL, 0, worker, NULL, 0, NULL); WaitForSingleObject(w, 5000); CloseHandle(w);
    CHECK(s_prio_seen == THREAD_PRIORITY_NORMAL);
    s_boot = 0;
    w = CreateThread(NULL, 0, worker, NULL, 0, NULL); WaitForSingleObject(w, 5000); CloseHandle(w);
    CHECK(s_prio_seen == THREAD_PRIORITY_LOWEST);

    /* ---- the wait ---- */
    s_win = make_window();
    CHECK(s_win != NULL);
    int closed = 0;
    Drive d; DWORD ms; int res;

    /* all built: returns when every worker is done, title restored, boot cleared */
    memset(&d, 0, sizeof d);
    start_workers(0);
    res = run_wait(&d, 1, &closed, &ms);
    CHECK(res == R1_PSO_DONE); CHECK(s_done == 10); CHECK(s_boot == 0); CHECK(s_quit == 0);
    title_is("RFoM");
    end_workers();

    /* the skip keys and a click: the window answers meanwhile and shows the progress; other keys reach the
     * window procedure, the skip ones do not; the workers go on at the lowest priority */
    static const struct { UINT msg; WPARAM wp; } skips[] = {
        { WM_KEYDOWN, VK_ESCAPE }, { WM_KEYDOWN, VK_SPACE }, { WM_KEYDOWN, VK_RETURN }, { WM_LBUTTONDOWN, 0 } };
    for (int i = 0; i < 4; i++) {
        memset(&d, 0, sizeof d); d.action = 1; d.msg = skips[i].msg; d.wp = skips[i].wp;
        s_keys_seen = s_skip_keys_seen = s_clicks_seen = 0;
        start_workers(1);
        res = run_wait(&d, 1, &closed, &ms);
        CHECK(res == R1_PSO_SKIPPED);
        CHECK(ms >= 250);   /* not ended by the 'A' key */
        CHECK(d.responsive);
        CHECK(!strcmp(d.title, "RFoM - Compiling shaders 0 / 10 - Esc, Space or a click: skip (the rest compile in play)"));
        CHECK(s_keys_seen == 1); CHECK(s_skip_keys_seen == 0); CHECK(s_clicks_seen == 0);
        CHECK(s_boot == 0); CHECK(s_quit == 0);
        CHECK(GetThreadPriority(s_th[0]) == THREAD_PRIORITY_LOWEST); CHECK(GetThreadPriority(s_th[1]) == THREAD_PRIORITY_LOWEST);
        title_is("RFoM");
        end_workers();
        CHECK(s_done == 10);   /* the rest still built */
    }

    /* prewarm off: a skip stops the workers */
    memset(&d, 0, sizeof d); d.action = 1; d.msg = WM_KEYDOWN; d.wp = VK_SPACE;
    start_workers(1);
    res = run_wait(&d, 0, &closed, &ms);
    CHECK(res == R1_PSO_SKIPPED); CHECK(s_quit == 1);
    end_workers();
    CHECK(s_done == 0);

    /* the budget */
    env("PORT_SHADER_PRELOAD_BUDGET", "1");
    memset(&d, 0, sizeof d);
    start_workers(1);
    res = run_wait(&d, 1, &closed, &ms);
    CHECK(res == R1_PSO_BUDGET); CHECK(ms >= 950 && ms < 3000); CHECK(s_quit == 0); CHECK(s_boot == 0);
    title_is("RFoM");
    end_workers();
    env_clear();

    /* the engine's closed flag */
    memset(&d, 0, sizeof d); d.action = 2; d.closed = &closed;
    start_workers(1);
    res = run_wait(&d, 1, &closed, &ms);
    CHECK(res == R1_PSO_CLOSED); CHECK(s_quit == 1); CHECK(ms < 3000);
    end_workers();
    closed = 0;

    /* the window closed and destroyed: ends the wait, WM_QUIT kept for the present loop */
    memset(&d, 0, sizeof d); d.action = 3;
    start_workers(1);
    res = run_wait(&d, 1, &closed, &ms);
    CHECK(res == R1_PSO_CLOSED); CHECK(s_quit == 1); CHECK(!IsWindow(s_win));
    end_workers();
    { MSG m; int q = 0; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) if (m.message == WM_QUIT) q = (int)m.wParam + 100; CHECK(q == 107); }

    /* destroyed without WM_QUIT (a window procedure that does not post one): IsWindow ends the wait */
    s_win = make_window(); s_post_quit = 0;
    memset(&d, 0, sizeof d); d.action = 3;
    start_workers(1);
    res = run_wait(&d, 1, &closed, &ms);
    CHECK(res == R1_PSO_CLOSED); CHECK(s_quit == 1); CHECK(!IsWindow(s_win)); CHECK(ms < 3000);
    end_workers();
    { MSG m; int q = 0; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) if (m.message == WM_QUIT) q = 1; CHECK(q == 0); }

    /* nothing to wait for */
    s_boot = 1;
    CHECK(r1_pso_wait(s_th, 0, NULL, &s_done, 10, &s_boot, &s_quit, &closed, 1) == R1_PSO_DONE); CHECK(s_boot == 0);

    /* ---- the hooks ---- */
    char* list = slurp(argv[1]);
    char* enc = slurp(argv[2]);
    if (list && enc) {
        CHECK(count(list, "r1_pso_preload.h\"") == 1);
        CHECK(count(list, "static HANDLE s_warm_threads[R1_PSO_MAX_THREADS];") == 1);
        CHECK(count(list, "static HANDLE s_warm_threads[8];") == 0);
        CHECK(count(list, "return !s_headless && s_hwnd && r1_pso_preload_on();") == 1);
        CHECK(count(list, "r1_pso_worker_priority(&s_r1_pso_boot);") == 1);
        CHECK(count(list, "SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST)") == 0);
        CHECK(count(list, "!(wait && wait[0] == '1') && !r1_pso_boot_wanted())) return;") == 1);
        CHECK(count(list, "s_r1_pso_boot = s_list_npp && r1_pso_boot_wanted();") == 1);
        CHECK(count(list, "if (!s_list_npp || (pw && pw[0] == '0' && !s_r1_pso_boot)) return;") == 1);
        CHECK(count(list, "if (s_r1_pso_boot) n = r1_pso_threads(si.dwNumberOfProcessors, s_list_npp);") == 1);
        CHECK(count(list, "r1_pso_wait(s_warm_threads, s_warm_nthreads, s_hwnd, &s_warm_done, s_list_npp, &s_r1_pso_boot, &s_warm_quit,") == 1);
        CHECK(count(list, "&s_window_closed, !(r1_pw && r1_pw[0] == '0'));") == 1);
        /* order inside eng_list_start: boot decided, then the count, then the threads */
        const char* b = strstr(list, "s_r1_pso_boot = s_list_npp");
        const char* n = strstr(list, "if (s_r1_pso_boot) n = r1_pso_threads");
        const char* c = strstr(list, "eng_warm_worker, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION");
        CHECK(b && n && c && b < n && n < c);
        const char* wp = strstr(list, "static void eng_list_wait_preload(void)");
        const char* ww = strstr(list, "if (s_r1_pso_boot) {   /* P1");
        CHECK(wp && ww && wp < ww && !strstr(ww + 1, "static void eng_list_wait_preload(void)"));
        /* the encode includes the list beside it and waits after the window and before the first frame */
        CHECK(count(enc, "#include \"rsx_vulkan_pipeline_list.inc\"") == 1);
        const char* cw = strstr(enc, "s_hwnd = eng_create_window(");
        const char* ls = strstr(enc, "eng_list_start();");
        const char* lw = strstr(enc, "eng_list_wait_preload();");
        const char* ac = ls ? strstr(ls, "s_active = 1;") : NULL;
        CHECK(cw && ls && lw && ac && cw < ls && ls < lw && lw < ac);
    }
    if (!s_fail) printf("r1_pso_preload: ok\n");
    return s_fail;
}
