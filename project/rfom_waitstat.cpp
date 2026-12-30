/*
 * rfom_waitstat: passive timing of Fall of Man's SPU job-list waits.
 *
 * The game waits for SPU work by re-polling two predicates in caller loops:
 *   func_005290DC (list, count): the list's per-SPU completion counters (+0x14, 6 ushorts) reached count
 *   func_005296E4 (list):        every queued entry of the list is done
 * (Ghidra 0x5290DC / 0x5296E4; callers: bucketer 0x70408, 0x1C326C, 0x1C9088, 0x1335A8, 0x1C821C ...).
 * A hook at the end of each predicate passes (kind, list, caller LR, result). The first "not done" for a key
 * on a thread stamps t0; the "done" that ends it adds the span to a small table. The hot path (a repeated
 * "not done") is one thread-local compare; the clock is read only when a wait starts and ends.
 * The scripted benchmark resets the table when it starts measuring and prints it in its summary .txt, so a
 * York run says which job list the frame waited on and for how long, with no extra run or trace.
 * RFOM_WAITSTAT=0 turns it off (the hooks return at once).
 * Kind 2: whole calls of the tagged wait functions (rfom_ftw_span in stubs.cpp). Kind 3: the RSX label/report
 * poll loops (rfom_rsxwait hooks in func_0007F01C / func_000D7570 / func_00091CA0), each wait split at the first
 * check that sees the GCM control register's `get` equal to `put` -- the FIFO walker had caught up -- so the
 * table says whether the frame waited on the walker or on what came after it.
 */
#include "rfom_waitstat.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

extern "C" uint8_t* const vm_base;
extern "C" void* cellGcmGetControlRegister(void);   /* the GUEST address of {put, get, ref} (cellGcmSys.c) */

namespace {
/* kind 3 only: ticks2 = the part of the wait until the FIFO walker's `get` reached `put`, behind = sum of the
 * bytes put - get when the wait began */
struct Entry { uint32_t kind, list, lr, tid; uint64_t waits, ticks, max_ticks, ticks2, behind; };
enum { N = 128 };
Entry s_tab[N];
unsigned s_used = 0, s_lost = 0;
SRWLOCK s_lock = SRWLOCK_INIT;
volatile LONG64 s_reset_qpc = 0;
LONG64 s_freq = 0;
struct Cur { uint32_t kind, list, lr; LONG64 t0; };
thread_local Cur t_cur = { 0, 0, 0, 0 };

int on(void)
{
    static volatile int s = -1;
    if (s < 0) { const char* e = getenv("RFOM_WAITSTAT"); s = e ? atoi(e) != 0 : 1; }
    return s;
}
LONG64 qpc(void) { LARGE_INTEGER v; QueryPerformanceCounter(&v); return v.QuadPart; }

void add(uint32_t kind, uint32_t list, uint32_t lr, LONG64 dt, LONG64 dt2 = 0, uint32_t behind = 0)
{
    AcquireSRWLockExclusive(&s_lock);
    unsigned i = 0;
    for (; i < s_used; i++) if (s_tab[i].kind == kind && s_tab[i].list == list && s_tab[i].lr == lr) break;
    if (i == s_used) {
        if (s_used == N) { s_lost++; ReleaseSRWLockExclusive(&s_lock); return; }
        s_tab[i] = Entry{ kind, list, lr, GetCurrentThreadId(), 0, 0, 0, 0, 0 };
        s_used++;
    }
    Entry& e = s_tab[i];
    e.waits++; e.ticks += (uint64_t)dt; e.ticks2 += (uint64_t)dt2; e.behind += behind;
    if ((uint64_t)dt > e.max_ticks) e.max_ticks = (uint64_t)dt;
    ReleaseSRWLockExclusive(&s_lock);
}

/* put - get of the GCM FIFO (IO offsets, big-endian in guest memory): 0 once the walker has caught up; 1 when
 * put has wrapped behind get (behind, size unknown) */
uint32_t fifo_behind(void)
{
    const uint32_t ea = (uint32_t)(uintptr_t)cellGcmGetControlRegister();
    const uint32_t put = _byteswap_ulong(*(volatile const uint32_t*)(vm_base + ea));
    const uint32_t get = _byteswap_ulong(*(volatile const uint32_t*)(vm_base + ea + 4));
    return put >= get ? put - get : 1u;
}
struct RsxCur { uint32_t site, lr, behind; LONG64 t0, tget, tlast; };
thread_local RsxCur t_rsx = { 0, 0, 0, 0, 0, 0 };
}  // namespace

extern "C" int rfom_waitstat_on(void) { return on(); }

extern "C" void rfom_waitstat_span(uint32_t tag, uint32_t lr, uint64_t ns)
{
    if (!on()) return;
    if (!s_freq) { LARGE_INTEGER v; QueryPerformanceFrequency(&v); s_freq = v.QuadPart; }
    add(2, tag, lr, (LONG64)((double)ns * (double)s_freq / 1e9));
}

/* RFOM_REPORT_NOWAIT (default on, =0 off): func_00091CA0 polls the 8-byte timestamp of the frame's last ZPASS
 * report, then reads the reports' value words. The runtime's walker writes GET_REPORT synchronously and always
 * stores 0xFFFF for a ZPASS report, and the flip (func_0009165C) clears only the timestamps, so a value word
 * already reading 0xFFFF is the value the walker will write: the wait only waits for the walker. */
extern "C" int rfom_report_nowait(uint32_t value)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_REPORT_NOWAIT"); en = !(e && e[0] == '0'); }
    return en && value == 0xFFFFu;
}

/* A wait is the run of "not done" checks at one (site, caller) ending in "done". A check more than 100 ms after
 * the previous one starts a new wait: the guest loops time out after ~2.5 s / 0.2 s and leave without a "done". */
extern "C" void rfom_rsxwait(uint32_t site, uint32_t lr, int done)
{
    if (!on()) return;
    RsxCur& c = t_rsx;
    const LONG64 now = qpc();
    if (!s_freq) { LARGE_INTEGER v; QueryPerformanceFrequency(&v); s_freq = v.QuadPart; }
    const bool same = c.t0 && c.site == site && c.lr == lr && now - c.tlast < s_freq / 10;
    if (!done) {
        const uint32_t b = fifo_behind();
        if (!same) c = RsxCur{ site, lr, b, now, b ? 0 : now, now };
        else { c.tlast = now; if (!c.tget && !b) c.tget = now; }
        return;
    }
    if (!same) return;                       /* done at the first check: no wait */
    const LONG64 c0 = c.t0, r = s_reset_qpc;
    c.t0 = 0;
    if (now <= r) return;
    const LONG64 t0 = c0 > r ? c0 : r;
    LONG64 tg = c.tget ? c.tget : now;       /* never caught up: all of it was the walker */
    if (tg < t0) tg = t0;
    add(3, site, lr, now - t0, tg - t0, c.behind);
}

extern "C" void rfom_waitstat(int kind, uint32_t list, uint32_t lr, int done)
{
    if (!on()) return;
    Cur& c = t_cur;
    const bool same = c.t0 && c.kind == (uint32_t)kind && c.list == list && c.lr == lr;
    if (!done) {
        if (!same) c = Cur{ (uint32_t)kind, list, lr, qpc() };
        return;
    }
    if (!same) return;                       /* done at the first poll: no wait */
    const LONG64 t1 = qpc(), r = s_reset_qpc;
    const LONG64 t0 = c.t0 > r ? c.t0 : r;   /* a wait begun before the reset counts from the reset */
    c.t0 = 0;
    if (t1 > t0) add((uint32_t)kind, list, lr, t1 - t0);
}

extern "C" void rfom_waitstat_reset(void)
{
    if (!on()) return;
    AcquireSRWLockExclusive(&s_lock);
    s_used = 0; s_lost = 0;
    s_reset_qpc = qpc();
    ReleaseSRWLockExclusive(&s_lock);
}

extern "C" void rfom_waitstat_dump(FILE* f, unsigned frames)
{
    if (!on() || !f) return;
    if (!s_freq) { LARGE_INTEGER v; QueryPerformanceFrequency(&v); s_freq = v.QuadPart; }
    AcquireSRWLockShared(&s_lock);
    Entry tab[N]; const unsigned n = s_used, lost = s_lost;
    memcpy(tab, s_tab, n * sizeof(Entry));
    ReleaseSRWLockShared(&s_lock);
    if (!n) return;
    std::sort(tab, tab + n, [](const Entry& a, const Entry& b) { return a.ticks > b.ticks; });
    const double ms = 1000.0 / (double)s_freq, fr = frames ? (double)frames : 1.0;
    unsigned shown = 0;
    fprintf(f, "job-list waits   RFOM_WAITSTAT (poll 0=0x5290DC counters, 1=0x5296E4 list; lr = caller return)\n");
    fprintf(f, "  poll lr         list        tid     waits   total_ms  ms/frame   avg_us    max_ms\n");
    for (unsigned i = 0; i < n && shown < 24; i++) {
        const Entry& e = tab[i];
        if (e.kind > 1) continue;
        shown++;
        fprintf(f, "  %u    0x%08X  0x%08X  %-6u  %-6llu  %9.1f  %8.3f  %7.1f  %8.3f\n", e.kind, e.lr, e.list, e.tid,
                (unsigned long long)e.waits, e.ticks * ms, e.ticks * ms / fr,
                e.waits ? e.ticks * ms * 1000.0 / (double)e.waits : 0.0, e.max_ticks * ms);
    }
    /* kind 2: whole calls of the tagged wait functions; 0x1C05C and 0x91CA0 do work around their wait too */
    fprintf(f, "wait-function spans   RFOM_WAITSTAT (whole calls of func_<fn>, incl. any work; lr = caller return)\n");
    fprintf(f, "  fn          lr          tid     calls   total_ms  ms/frame   avg_us    max_ms\n");
    for (unsigned i = 0, k = 0; i < n && k < 16; i++) {
        const Entry& e = tab[i];
        if (e.kind != 2) continue;
        k++;
        fprintf(f, "  0x%08X  0x%08X  %-6u  %-6llu  %9.1f  %8.3f  %7.1f  %8.3f\n", e.list, e.lr, e.tid,
                (unsigned long long)e.waits, e.ticks * ms, e.ticks * ms / fr,
                e.waits ? e.ticks * ms * 1000.0 / (double)e.waits : 0.0, e.max_ticks * ms);
    }
    /* kind 3: walker_ms = until the published `get` reached `put` (the FIFO walker caught up; `get` is published
     * at a RELEASE, a JUMP and the end of a pass), after_ms = the rest, until the label/report/counter held */
    fprintf(f, "RSX label waits   RFOM_WAITSTAT (site 0x7F01C flip label, 0x91CA0 report, 0xD7570 = PPU worker job, not RSX; lr = caller)\n");
    fprintf(f, "  site        lr          tid     waits   total_ms  ms/frame  walker_ms  after_ms   avg_us    max_ms  avg_behind_B\n");
    for (unsigned i = 0, k = 0; i < n && k < 16; i++) {
        const Entry& e = tab[i];
        if (e.kind != 3) continue;
        k++;
        fprintf(f, "  0x%08X  0x%08X  %-6u  %-6llu  %9.1f  %8.3f  %9.1f  %8.1f  %7.1f  %8.3f  %llu\n", e.list, e.lr, e.tid,
                (unsigned long long)e.waits, e.ticks * ms, e.ticks * ms / fr, e.ticks2 * ms, (e.ticks - e.ticks2) * ms,
                e.waits ? e.ticks * ms * 1000.0 / (double)e.waits : 0.0, e.max_ticks * ms,
                (unsigned long long)(e.waits ? e.behind / e.waits : 0));
    }
    if (lost) fprintf(f, "  (%u waits not recorded: table full)\n", lost);
}
