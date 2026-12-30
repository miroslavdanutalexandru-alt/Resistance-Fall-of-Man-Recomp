/* test_spu_poll_wake.c -- spu_poll_wake.h: a job-list kick ends an SPU
 * DMA-poll nap early; with no kick the timer still ends it.
 *
 *   clang-cl /nologo /O2 test_spu_poll_wake.c && test_spu_poll_wake.exe
 *   test_spu_poll_wake.exe off      (SPU_POLL_KICK_WAKE=0: timer only)
 */
#define SPU_POLL_WAKE_IMPL
#include "../spu_poll_wake.h"
#include <stdio.h>
#include <string.h>

static double now_ms(void)
{
    static LARGE_INTEGER f; LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

typedef struct { LONGLONG nap_us; int woke_by_kick; double ms; volatile LONG ready, go; } nap_job;

static DWORD WINAPI napper(LPVOID p)
{
    nap_job* j = (nap_job*)p;
    HANDLE t = CreateWaitableTimerExW(NULL, NULL, 0x00000002u, TIMER_ALL_ACCESS);
    if (!t) t = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
    (void)spu_nap_slot();                    /* allocate before timing */
    LARGE_INTEGER d; d.QuadPart = -j->nap_us * 10;
    SetWaitableTimer(t, &d, 0, NULL, NULL, FALSE);
    InterlockedExchange(&j->ready, 1);
    while (j->go < 0) SwitchToThread();      /* race case: the poll read is done, the nap not begun */
    const double t0 = now_ms();
    j->woke_by_kick = spu_poll_nap_wait(t);
    j->ms = now_ms() - t0;
    CloseHandle(t);
    return 0;
}

/* Run one nap of nap_us; kick after kick_ms (< 0 = never). */
static nap_job run(LONGLONG nap_us, int kick_ms)
{
    nap_job j; memset(&j, 0, sizeof j); j.nap_us = nap_us;
    HANDLE th = CreateThread(NULL, 0, napper, &j, 0, NULL);
    while (!j.ready) SwitchToThread();
    if (kick_ms >= 0) {
        Sleep((DWORD)kick_ms);
        /* the napper may not have reached the wait yet: keep kicking until it
         * advertised itself, as repeated guest kicks would */
        for (int k = 0; k < 200 && !g_spu_nap_mask; k++) Sleep(1);
        spu_poll_kick();
    }
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    return j;
}

int main(int argc, char** argv)
{
    const int off = argc > 1 && !strcmp(argv[1], "off");
    if (off) _putenv("SPU_POLL_KICK_WAKE=0");
    int fail = 0;

    /* 1) no kick: the 30 ms timer ends the nap */
    nap_job a = run(30000, -1);
    printf("timer only : woke_by_kick=%d %.1f ms\n", a.woke_by_kick, a.ms);
    if (a.woke_by_kick || a.ms < 25.0) fail |= 1;

    /* 2) kick at ~5 ms into a 500 ms nap */
    nap_job b = run(500000, 5);
    printf("kick       : woke_by_kick=%d %.1f ms\n", b.woke_by_kick, b.ms);
    if (off) { if (b.woke_by_kick || b.ms < 450.0) fail |= 2; }
    else if (!b.woke_by_kick || b.ms > 100.0) fail |= 2;

    /* 3) a kick with nobody napping is a no-op and leaves no stale signal
     *    that ends the next nap at once */
    const LONG w0 = g_spu_nap_kick_wakes;
    spu_poll_kick();
    if (g_spu_nap_kick_wakes != w0) fail |= 4;
    nap_job c = run(30000, -1);
    printf("idle kick  : woke_by_kick=%d %.1f ms\n", c.woke_by_kick, c.ms);
    if (c.woke_by_kick || c.ms < 25.0) fail |= 4;

    /* 5) the race: a kick after the poll's read but before the napper
     *    advertised itself finds the mask clear; the generation still ends
     *    the nap (it slept the whole timer before) */
    {
        nap_job d; memset(&d, 0, sizeof d); d.nap_us = 500000; d.go = -1;
        HANDLE th = CreateThread(NULL, 0, napper, &d, 0, NULL);
        while (!d.ready) SwitchToThread();
        if (g_spu_nap_mask) fail |= 16;
        spu_poll_kick();
        InterlockedExchange(&d.go, 0);
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
        printf("early kick : woke_by_kick=%d %.1f ms\n", d.woke_by_kick, d.ms);
        if (off) { if (d.woke_by_kick || d.ms < 450.0) fail |= 16; }
        else if (!d.woke_by_kick || d.ms > 100.0) fail |= 16;
        /* the kick was consumed: the same thread's next nap sleeps */
    }

    /* 4) the mask is clear after every nap */
    if (g_spu_nap_mask) fail |= 8;

    printf("%s (%s)\n", fail ? "FAIL" : "PASS", off ? "SPU_POLL_KICK_WAKE=0" : "default");
    return fail;
}
