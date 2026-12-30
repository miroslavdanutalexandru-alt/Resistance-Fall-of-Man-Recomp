/* P1: OLD's shader precompile before play (rsx_d3d12_backend.c psow_boot_build / rsx_pso_precompile_boot).
 * Included into CE's rsx_vulkan_pipeline_list.inc (generated copy) and into test_r1_pso_preload.c.
 *
 * On: RSX_PSO_PRECOMPILE when set (port_native_parse_bool, atoi for other text), else PORT_SHADER_PRELOAD
 * (default on); CE's PS3RECOMP_PSO_WAIT=0/1 only when neither OLD switch says. On means: the pipeline list's
 * workers run at normal priority on RSX_PSO_PRECOMPILE_THREADS threads (default every core but one, 1..64)
 * and the render thread waits for them before the first frame, pumping the game window's messages.
 * Esc / Space / Enter / a click on the window skips; PORT_SHADER_PRELOAD_BUDGET (RSX_PSO_PRECOMPILE_BUDGET)
 * seconds stops it; a closed window ends it. The rest keep building in play at the lowest priority
 * (CE's background warm-up), or stop when PS3RECOMP_PSO_PREWARM=0. Progress: the window title and
 * [PSOWARM] lines, as OLD's panel and log. */
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "../../port_native_summary.h"

#define R1_PSO_MAX_THREADS 64

static int r1_pso_preload_on(void)
{
    const char* v = getenv("RSX_PSO_PRECOMPILE");
    if (v && *v) return port_native_parse_bool(v, atoi(v) != 0);
    const int b = port_native_parse_bool(getenv("PORT_SHADER_PRELOAD"), -1);
    if (b >= 0) return b;
    const char* w = getenv("PS3RECOMP_PSO_WAIT");
    if (w && (w[0] == '0' || w[0] == '1')) return w[0] == '1';
    return 1;
}

static unsigned r1_pso_threads(unsigned cores, unsigned records)
{
    const char* v = getenv("RSX_PSO_PRECOMPILE_THREADS");
    int n = v ? atoi(v) : 0;
    if (n < 1) n = (int)cores - 1;
    if (n < 1) n = 1;
    if (n > R1_PSO_MAX_THREADS) n = R1_PSO_MAX_THREADS;
    if (records && (unsigned)n > records) n = (int)records;
    return (unsigned)n;
}

/* Same parse as OLD and R2/R3: unset/empty/non-numeric -> the alias, then 0; negative clamps to 0; 0 = no limit. */
static long r1_pso_budget_s(void)
{
    static const char* const names[2] = { "PORT_SHADER_PRELOAD_BUDGET", "RSX_PSO_PRECOMPILE_BUDGET" };
    for (int i = 0; i < 2; i++) {
        const char* bv = getenv(names[i]);
        if (!bv || !*bv) continue;
        char* end = NULL;
        const long v = strtol(bv, &end, 10);
        if (end == bv) continue;
        return v < 0 ? 0 : v;
    }
    return 0;
}

/* A worker's priority: normal while play waits for it, else CE's lowest. Re-read after setting, so a
 * worker that starts as the wait ends cannot stay at normal. */
static void r1_pso_worker_priority(volatile LONG* boot)
{
    if (*boot) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    if (!*boot) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
}

static int r1_pso_skip_msg(const MSG* m, HWND hwnd)
{
    return m->hwnd == hwnd && (m->message == WM_LBUTTONDOWN ||
           (m->message == WM_KEYDOWN && (m->wParam == VK_ESCAPE || m->wParam == VK_SPACE || m->wParam == VK_RETURN)));
}

enum { R1_PSO_DONE = 0, R1_PSO_SKIPPED = 1, R1_PSO_BUDGET = 2, R1_PSO_CLOSED = 3 };

/* Wait for the n workers (all done = every handle signalled). Returns R1_PSO_*. On a stop the workers go to the
 * lowest priority (and quit when prewarm is off or the window closed) and the wait returns without them. */
static int r1_pso_wait(HANDLE* th, unsigned n, HWND hwnd, volatile LONG* done, unsigned total,
                       volatile LONG* boot, volatile LONG* quit, const volatile int* closed, int prewarm)
{
    if (!n || !total) { *boot = 0; return R1_PSO_DONE; }
    const long budget_s = r1_pso_budget_s();
    fprintf(stderr, "[PSOWARM] shader precompile: building all %u pipelines in the list before the first frame on %u threads%c",
            total, n, 10);
    fflush(stderr);
    char title[256] = "";
    if (hwnd) GetWindowTextA(hwnd, title, sizeof title);
    LARGE_INTEGER q0, qf; QueryPerformanceCounter(&q0); QueryPerformanceFrequency(&qf);
    const ULONGLONG t_start = GetTickCount64();
    int res = -1, skip = 0, got_quit = 0, quit_code = 0;
    LONG last_pct = -1; ULONGLONG last_ui = 0; LONG shown = -1;
    for (;;) {
        const int live = WaitForMultipleObjects(n, th, TRUE, 0) == WAIT_TIMEOUT;
        const LONG d = *done;
        const ULONGLONG now = GetTickCount64();
        if (live) {
            if ((closed && *closed) || got_quit || (hwnd && !IsWindow(hwnd))) res = R1_PSO_CLOSED;
            else if (budget_s > 0 && now - t_start >= (ULONGLONG)budget_s * 1000u) res = R1_PSO_BUDGET;
            else if (skip) res = R1_PSO_SKIPPED;
        }
        if (res >= 0) {
            static const char* const why[4] = { "", "skipped by the user", "time budget reached (PORT_SHADER_PRELOAD_BUDGET)",
                                                "window closed" };
            InterlockedExchange(boot, 0);
            const int stop = res == R1_PSO_CLOSED || !prewarm;
            if (stop) InterlockedExchange(quit, 1);
            for (unsigned t = 0; t < n; t++) SetThreadPriority(th[t], THREAD_PRIORITY_LOWEST);
            fprintf(stderr, "[PSOWARM] shader precompile: %s at %ld/%u; the remaining pipelines are built %s%c", why[res], (long)d,
                    total, res == R1_PSO_CLOSED ? "never (quitting)" : stop ? "on demand during play"
                                                                           : "by background threads during play", 10);
            fflush(stderr);
            break;
        }
        if (now - last_ui >= 100 || !live) {
            last_ui = now;
            if (hwnd && d != shown) {
                char b[400];
                snprintf(b, sizeof b, "%s%sCompiling shaders %ld / %u - Esc, Space or a click: skip (the rest compile in play)",
                         title, title[0] ? " - " : "", (long)d, total);
                SetWindowTextA(hwnd, b);
                shown = d;
            }
            const LONG pct = (LONG)((long long)d * 10 / (long long)total) * 10;
            if (pct != last_pct) {
                last_pct = pct;
                LARGE_INTEGER q; QueryPerformanceCounter(&q);
                fprintf(stderr, "[PSOWARM] shader precompile: %ld/%u pipelines (%ld%%, %.0f ms)%c", (long)d, total, (long)pct,
                        (double)(q.QuadPart - q0.QuadPart) * 1000.0 / (double)qf.QuadPart, 10);
                fflush(stderr);
            }
        }
        if (!live) { res = R1_PSO_DONE; InterlockedExchange(boot, 0); break; }
        /* the game window belongs to this thread: keep it responsive; the skip keys are taken here */
        MSG m;
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { got_quit = 1; quit_code = (int)m.wParam; continue; }
            if (r1_pso_skip_msg(&m, hwnd)) { skip = 1; continue; }
            TranslateMessage(&m); DispatchMessageA(&m);
        }
        Sleep(15);
    }
    if (hwnd && IsWindow(hwnd)) SetWindowTextA(hwnd, title);
    if (got_quit) PostQuitMessage(quit_code);   /* the present loop's pump sees it as before */
    return res;
}
