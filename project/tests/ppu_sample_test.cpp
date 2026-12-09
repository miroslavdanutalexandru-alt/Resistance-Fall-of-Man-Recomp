/*
 * ppu_sample_test.cpp -- PORT_PPU_SAMPLE (project/port_ppu_sample.cpp) on a fake lifted table.
 *
 * A worker thread plays the game's main thread: it spins ~3/4 of the time in
 * lifted function A and ~1/4 in B, and in C it sleeps (blocked in host code).
 * The sampler must name A > B, attribute the Sleep samples to C (nearest game
 * return address) as "wait", and see nothing at all when PORT_PPU_SAMPLE is off.
 *
 * Build (x64 Developer prompt, from project\):
 *   clang-cl /nologo /O1 /EHsc /std:c++17 /Zi tests\ppu_sample_test.cpp port_ppu_sample.cpp ^
 *            /Fe:..\build_tests\ppu_sample_test.exe /link /INCREMENTAL:NO dbghelp.lib winmm.lib
 * (/INCREMENTAL:NO: with incremental-link thunks &func_A is not the code; the game links with lld-link, which has none)
 */
#define _CRT_SECURE_NO_WARNINGS
#include "../port_ppu_sample.h"
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" volatile int g_ps3_host_paused = 0;
extern "C" uint32_t spu_registry_size(void) { return 0; }
extern "C" int spu_registry_entry(uint32_t, void**, uint32_t*) { return 0; }

static volatile uint64_t g_sink;
/* the spin is inline in the "lifted" functions, so they own the self samples */
#define SPIN(n) do { uint64_t x = g_sink; for (unsigned i = 0; i < (n); i++) x = x * 6364136223846793005ull + 1; g_sink = x; } while (0)
extern "C" __declspec(noinline) void func_A(void*) { SPIN(6000000u); }
extern "C" __declspec(noinline) void func_B(void*) { SPIN(2000000u); }
extern "C" __declspec(noinline) void func_C(void*) { Sleep(4); g_sink += 3; }

struct fe { uint64_t addr; void (*func)(void*); const char* name; };
extern "C" const fe function_table[] = {
    { 0x10000, func_A, "A" }, { 0x20000, func_B, "B" }, { 0x30000, func_C, "C" }, { 0, 0, 0 } };
extern "C" const uint64_t function_table_count = 3;

static int64_t g_qa, g_qb, g_qc, g_q0, g_q1;
static int64_t qpc() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }
static DWORD WINAPI worker(LPVOID p)
{
    const ULONGLONG end = GetTickCount64() + (ULONGLONG)(uintptr_t)p;
    port_ppu_sample_frame();
    g_q0 = qpc();
    for (unsigned k = 0; GetTickCount64() < end; k++) {
        port_ppu_sample_frame();
        int64_t t0 = qpc(); func_A(0);
        int64_t t1 = qpc(); func_B(0);
        int64_t t2 = qpc();
        if (k % 4 == 0) func_C(0);   /* not every loop: the sleep must not phase-lock the loop to the sampler */
        int64_t t3 = qpc();
        g_qa += t1 - t0; g_qb += t2 - t1; g_qc += t3 - t2;
    }
    g_q1 = qpc();
    return 0;
}

static double pct(const char* rep, const char* section, const char* name)
{
    const char* s = strstr(rep, section);
    if (!s) return -1;
    const char* e = strstr(s + 1, "[ppu-sample] top");
    const char* n = strstr(s, name);
    if (!n || (e && n > e)) return 0;
    const char* l = n; while (l > s && l[-1] != '\n') l--;
    int rank; double tot, run, wait;
    if (sscanf(l, "[ppu-sample] %d %lf%% %lf%% %lf%%", &rank, &tot, &run, &wait) != 4) return -1;
    return tot;
}
static double wait_pct(const char* rep, const char* section, const char* name)
{
    const char* s = strstr(rep, section); if (!s) return -1;
    const char* n = strstr(s, name); if (!n) return 0;
    const char* l = n; while (l > s && l[-1] != '\n') l--;
    int rank; double tot, run, wait;
    if (sscanf(l, "[ppu-sample] %d %lf%% %lf%% %lf%%", &rank, &tot, &run, &wait) != 4) return -1;
    return wait;
}

int main(int argc, char** argv)
{
    int fail = 0;
    if (argc > 1 && !strcmp(argv[1], "off")) {
        /* off: no thread, no state change beyond -1, no report */
        _putenv("PORT_PPU_SAMPLE=0");
        HANDLE t = CreateThread(NULL, 0, worker, (LPVOID)(uintptr_t)200, 0, NULL);
        WaitForSingleObject(t, INFINITE);
        if (g_port_ppu_sample_state != -1) { printf("FAIL off: state %d\n", g_port_ppu_sample_state); return 1; }
        FILE* f = tmpfile(); port_ppu_sample_report(f, 10);
        if (f && ftell(f) != 0) { printf("FAIL off: report written\n"); return 1; }
        printf("PASS off\n");
        return 0;
    }
    _putenv("PORT_PPU_SAMPLE=1");
    const int window = argc > 1 && !strcmp(argv[1], "window");   /* + the 5 s window line and report file */
    _putenv(window ? "PORT_PPU_SAMPLE_SEC=5" : "PORT_PPU_SAMPLE_SEC=600");
    if (argc > 1 && !strcmp(argv[1], "exitprocess")) {
        /* ExitProcess skips atexit: the TLS callback must still print the report (to stderr) */
        HANDLE t = CreateThread(NULL, 0, worker, (LPVOID)(uintptr_t)500, 0, NULL);
        WaitForSingleObject(t, INFINITE);
        ExitProcess(0);
    }
    HANDLE t = CreateThread(NULL, 0, worker, (LPVOID)(uintptr_t)(window ? 6000 : 3000), 0, NULL);
    WaitForSingleObject(t, INFINITE);
    if (g_port_ppu_sample_state != 1) { printf("FAIL on: state %d\n", g_port_ppu_sample_state); return 1; }
    static char rep[1 << 16];
    FILE* f = fopen("ppu_sample_test_report.txt", "w+");
    port_ppu_sample_report(f, 10);
    rewind(f); size_t n = fread(rep, 1, sizeof rep - 1, f); rep[n] = 0; fclose(f);
    remove("ppu_sample_test_report.txt");
    fputs(rep, stdout);
    const char* SELF = "top functions by self time";
    const char* ATTR = "top game functions incl.";
    const double a = pct(rep, SELF, "func_00010000"), b = pct(rep, SELF, "func_00020000");
    const double ca = pct(rep, ATTR, "func_00030000"), cw = wait_pct(rep, ATTR, "func_00030000");
    printf("A self %.1f%%, B self %.1f%%, C incl %.1f%% (wait %.1f%%)\n", a, b, ca, cw);
    /* the shares the worker measured itself (QPC around each call) */
    const double all = (double)(g_q1 - g_q0);
    const double ea = 100.0 * (double)g_qa / all, eb = 100.0 * (double)g_qb / all, ec = 100.0 * (double)g_qc / all;
    printf("measured: A %.1f%%, B %.1f%%, C %.1f%%\n", ea, eb, ec);
    if (!(a > 0.75 * ea && a < 1.25 * ea)) { printf("FAIL A share off the measured one\n"); fail = 1; }
    if (!(b > 0.75 * eb && b < 1.25 * eb)) { printf("FAIL B share off the measured one\n"); fail = 1; }
    if (!(ca > 0.6 * ec && ca < 1.4 * ec)) { printf("FAIL C (Sleep) not charged to the game function\n"); fail = 1; }
    if (!(cw > 0.6 * ca)) { printf("FAIL C's samples not counted as wait\n"); fail = 1; }
    printf(fail ? "FAIL\n" : "PASS on\n");
    return fail;
}
