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
 */
#include "rfom_waitstat.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

namespace {
struct Entry { uint32_t kind, list, lr, tid; uint64_t waits, ticks, max_ticks; };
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

void add(uint32_t kind, uint32_t list, uint32_t lr, LONG64 dt)
{
    AcquireSRWLockExclusive(&s_lock);
    unsigned i = 0;
    for (; i < s_used; i++) if (s_tab[i].kind == kind && s_tab[i].list == list && s_tab[i].lr == lr) break;
    if (i == s_used) {
        if (s_used == N) { s_lost++; ReleaseSRWLockExclusive(&s_lock); return; }
        s_tab[i] = Entry{ kind, list, lr, GetCurrentThreadId(), 0, 0, 0 };
        s_used++;
    }
    Entry& e = s_tab[i];
    e.waits++; e.ticks += (uint64_t)dt;
    if ((uint64_t)dt > e.max_ticks) e.max_ticks = (uint64_t)dt;
    ReleaseSRWLockExclusive(&s_lock);
}
}  // namespace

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
    fprintf(f, "job-list waits   RFOM_WAITSTAT (poll 0=0x5290DC counters, 1=0x5296E4 list; lr = caller return)\n");
    fprintf(f, "  poll lr         list        tid     waits   total_ms  ms/frame   avg_us    max_ms\n");
    for (unsigned i = 0; i < n && i < 24; i++) {
        const Entry& e = tab[i];
        fprintf(f, "  %u    0x%08X  0x%08X  %-6u  %-6llu  %9.1f  %8.3f  %7.1f  %8.3f\n", e.kind, e.lr, e.list, e.tid,
                (unsigned long long)e.waits, e.ticks * ms, e.ticks * ms / fr,
                e.waits ? e.ticks * ms * 1000.0 / (double)e.waits : 0.0, e.max_ticks * ms);
    }
    if (lost) fprintf(f, "  (%u waits not recorded: table full)\n", lost);
}
