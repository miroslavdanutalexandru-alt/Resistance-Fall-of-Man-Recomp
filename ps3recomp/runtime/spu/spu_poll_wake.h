/*
 * spu_poll_wake.h - let a PPU job-list kick cut short an SPU DMA-poll nap.
 *
 * Resistance port: Fall of Man's WWS policy module (pm_wwsjob, idle scan at
 * pc 0x2298) polls a job list with the same DMA GET until the PPU kicks it.
 * After 256 identical transfers spu_dma.h backs off with spu_poll_nap(), a
 * real timer sleep. The kick (cellSpursReadyCountStore, called from the
 * game's kick at 0x528F34) only woke the SPURS kernel thread, and the kernel
 * skips busy lanes -- so a lane already inside the idle scan heard about new
 * work only when its nap timer ran out, on every one of the 7+ serial
 * kick/wait round trips a York frame makes (bucketer, collision, solver,
 * geomcullclip, anim, render db).
 *
 * Each napping thread owns an auto-reset event in a small slot table and
 * advertises itself in g_spu_nap_mask while it sleeps; spu_poll_kick() signals
 * every advertised slot. The nap waits on {timer, event}, so the timer still
 * bounds it and the poll semantics do not change: a kick only makes the
 * poller re-read sooner. A kick that lands between the poll's read and the
 * nap would find the mask still clear, so every kick also bumps
 * g_spu_nap_kick_gen before it reads the mask, and a napper compares the
 * generation after advertising itself with the one it saw when its last nap
 * ended (Dekker order: each side writes, then reads the other's word, so one
 * of them sees the other). A changed generation skips the sleep; a stale
 * signal or generation costs one extra re-poll. SPU_POLL_KICK_WAKE=0 restores
 * the timer-only nap.
 *
 * Define SPU_POLL_WAKE_IMPL in exactly one translation unit (spu_channels.c).
 */
#ifndef PS3RECOMP_SPU_POLL_WAKE_H
#define PS3RECOMP_SPU_POLL_WAKE_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdlib.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { SPU_NAP_SLOTS = 32 };

extern volatile LONG g_spu_nap_mask;               /* bit n: slot n is napping */
extern HANDLE        g_spu_nap_ev[SPU_NAP_SLOTS];  /* auto-reset, one per napping thread */
extern volatile LONG g_spu_nap_next;               /* slots handed out */
extern volatile LONG g_spu_nap_kick_wakes;         /* kicks that signalled >= 1 napper (stats/tests) */
extern volatile LONG g_spu_nap_kick_gen;           /* every kick; a napper skips its sleep if it moved */

static inline int spu_poll_kick_wake_on(void)
{
    static volatile int s_on = -1;
    if (s_on < 0) { const char* e = getenv("SPU_POLL_KICK_WAKE"); s_on = e ? atoi(e) != 0 : 1; }
    return s_on;
}

/* The calling thread's slot, or -1 (table full / event creation failed).
 * One definition (IMPL block) so a thread gets one slot whichever TU naps. */
int spu_nap_slot(void);
/* The kick generation the calling thread last saw (set with its slot and at
 * the end of every nap). */
LONG* spu_nap_seen(void);

/* PPU side: new work was published; wake every thread napping in a poll. */
static inline void spu_poll_kick(void)
{
    InterlockedIncrement(&g_spu_nap_kick_gen);    /* full barrier: published work, then the mask */
    LONG m = g_spu_nap_mask;
    if (!m) return;
    InterlockedIncrement(&g_spu_nap_kick_wakes);
    while (m) {
        unsigned long i;
        _BitScanForward(&i, (unsigned long)m);
        m &= m - 1;
        if (g_spu_nap_ev[i]) SetEvent(g_spu_nap_ev[i]);
    }
}

/* SPU side: sleep on `timer` (already armed by the caller), returning early on
 * a kick. Returns 1 if a kick ended the nap, 0 on timer expiry. */
static inline int spu_poll_nap_wait(HANDLE timer)
{
    const int slot = spu_poll_kick_wake_on() ? spu_nap_slot() : -1;
    if (slot < 0) { WaitForSingleObject(timer, INFINITE); return 0; }
    /* Advertise first, then wait: a kick after the OR signals the event and
     * the wait returns at once (auto-reset keeps the signal until then). */
    InterlockedOr(&g_spu_nap_mask, (LONG)(1u << slot));
    LONG* seen = spu_nap_seen();
    const LONG gen = g_spu_nap_kick_gen;
    DWORD r = WAIT_OBJECT_0 + 1;
    if (gen == *seen) {
        HANDLE h[2] = { timer, g_spu_nap_ev[slot] };
        r = WaitForMultipleObjects(2, h, FALSE, INFINITE);
    }
    InterlockedAnd(&g_spu_nap_mask, ~(LONG)(1u << slot));
    *seen = g_spu_nap_kick_gen;
    if (r == WAIT_OBJECT_0 + 1) { CancelWaitableTimer(timer); return 1; }
    return 0;
}

#ifdef __cplusplus
}
#endif

#else  /* !_WIN32: the nap is Sleep(1) there; nothing to wake */
static inline void spu_poll_kick(void) {}
#endif

#endif /* PS3RECOMP_SPU_POLL_WAKE_H */

/* Outside the include guard: spu_channels.c gets this header through spu_dma.h
 * first, then defines SPU_POLL_WAKE_IMPL and includes it again. */
#if defined(_WIN32) && defined(SPU_POLL_WAKE_IMPL) && !defined(PS3RECOMP_SPU_POLL_WAKE_IMPL_DONE)
#define PS3RECOMP_SPU_POLL_WAKE_IMPL_DONE
#ifdef __cplusplus
extern "C" {
#endif
volatile LONG g_spu_nap_mask;
HANDLE        g_spu_nap_ev[SPU_NAP_SLOTS];
volatile LONG g_spu_nap_next;
volatile LONG g_spu_nap_kick_wakes;
volatile LONG g_spu_nap_kick_gen;
static __declspec(thread) LONG t_spu_nap_seen;
LONG* spu_nap_seen(void) { return &t_spu_nap_seen; }
int spu_nap_slot(void)
{
    static __declspec(thread) int t_slot = -2;
    if (t_slot == -2) {
        t_slot = -1;
        t_spu_nap_seen = g_spu_nap_kick_gen;
        const LONG n = InterlockedIncrement(&g_spu_nap_next) - 1;
        if (n < SPU_NAP_SLOTS) {
            HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
            if (ev) { g_spu_nap_ev[n] = ev; MemoryBarrier(); t_slot = (int)n; }
        } else if (n == SPU_NAP_SLOTS) {
            fprintf(stderr, "[spu-nap] wake slot table full (%d threads): later napping threads use the timer only\n",
                    (int)SPU_NAP_SLOTS);
        }
    }
    return t_slot;
}
#ifdef __cplusplus
}
#endif
#endif
