/*
 * rfom_profile: in-process whole-frame profiler for the scripted benchmark. RFOM_PROFILE=1 turns it on (off by
 * default; no cost when off). It needs no admin rights and no external tool (nsys / ETW need admin here).
 *
 * While the benchmark measures, one sampler thread at RFOM_PROFILE_HZ (default 1000, 100..4000) does:
 *  - every tick: QueryThreadCycleTime on every thread of the process; a thread whose cycle count moved since the
 *    last tick by at least RFOM_PROFILE_MINCYC cycles (default 50000) ran in that interval, and only those are suspended for an instant to read their RIP
 *    (GetThreadContext CONTROL; nothing is allocated or logged while a thread is suspended). Idle threads are
 *    never touched, so a sleeping lane costs nothing.
 *  - every RFOM_PROFILE_STATE_DIV ticks (default 40 = 25 Hz; one call walks every process on the system, ~7 ms): NtQuerySystemInformation(SystemProcessInformation)
 *    for the kernel's own view of each thread: state (running / ready / waiting), wait reason, context switches
 *    and kernel+user time. Allowed without admin rights for the caller's own process.
 *  - rfom_profile_frame() stamps the QPC of every game frame (rfx_frame_tick).
 * At the end of the measurement it writes into the benchmark run folder:
 *  profile_meta.txt     QPC frequency, rate, counts, the sampler's own CPU time (its overhead)
 *  profile_threads.csv  idx, tid, name (SetThreadDescription), cycles at begin / end
 *  profile_modules.csv  base, size, path of every loaded module (RIP -> module + RVA -> play.map symbol)
 *  profile_frames.csv   frame, qpc
 *  profile_states.csv   qpc, idx, state, wait_reason, ctx_switches, cpu_100ns
 *  profile_samples.bin  "RFPS" v1 header, then {u64 qpc, u32 idx, u32 0, u64 rip} per sample
 * tools/r1_profile_sum.py turns these into the per-frame breakdown (per thread run/ready/wait, top self time by
 * symbol, spikes with what ran in them).
 */
#include "rfom_profile.h"
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static_assert(sizeof(void*) == 8, "x64 only: SYSTEM_PROCESS_INFORMATION offsets");

namespace {
struct Sample { uint64_t qpc; uint32_t idx, pad; uint64_t rip; };
struct State { uint64_t qpc; uint32_t idx, state, reason, ctxsw; uint64_t cpu; };
struct Thr { DWORD tid; HANDLE h; ULONG64 last, c0, c1; wchar_t name[64]; bool dead; };

enum { MAX_THR = 256 };
Thr s_thr[MAX_THR];
unsigned s_nthr = 0;
Sample* s_samp = nullptr; size_t s_nsamp = 0, s_capsamp = 0, s_lostsamp = 0;
State* s_st = nullptr;    size_t s_nst = 0, s_capst = 0, s_lostst = 0;
uint64_t* s_frames = nullptr; volatile LONG s_nframes = 0; enum { MAX_FRAMES = 200000 };
volatile LONG s_on = 0, s_stop = 0;
HANDLE s_thread = nullptr; DWORD s_self = 0;
char s_dir[MAX_PATH];
int s_hz = 1000, s_div = 40; uint64_t s_mincyc = 50000;
uint64_t s_ticks = 0, s_late = 0, s_failed = 0, s_qpc0 = 0, s_qpc1 = 0;
unsigned char* s_nt = nullptr; ULONG s_ntcap = 0;

typedef LONG (NTAPI* NtQSI)(ULONG, PVOID, ULONG, PULONG);
typedef HRESULT (WINAPI* GetDesc)(HANDLE, PWSTR*);
NtQSI s_ntqsi = nullptr; GetDesc s_getdesc = nullptr;

int env_int(const char* n, int def, int lo, int hi)
{
    const char* e = getenv(n);
    if (!e || !*e) return def;
    const int v = atoi(e);
    return v < lo ? lo : v > hi ? hi : v;
}
uint64_t qpc(void) { LARGE_INTEGER v; QueryPerformanceCounter(&v); return (uint64_t)v.QuadPart; }

unsigned thread_index(DWORD tid)
{
    for (unsigned i = 0; i < s_nthr; i++) if (s_thr[i].tid == tid) return i;
    if (s_nthr == MAX_THR || tid == s_self) return ~0u;
    Thr& t = s_thr[s_nthr];
    memset(&t, 0, sizeof t);
    t.tid = tid;
    t.h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    if (t.h) {
        QueryThreadCycleTime(t.h, &t.last);
        t.c0 = t.c1 = t.last;
        PWSTR d = nullptr;
        if (s_getdesc && SUCCEEDED(s_getdesc(t.h, &d)) && d) { wcsncpy_s(t.name, d, _TRUNCATE); LocalFree(d); }
    }
    return s_nthr++;
}

/* SystemProcessInformation (5): SYSTEM_PROCESS_INFORMATION {NextEntryOffset u32 @0, NumberOfThreads u32 @4,
 * UniqueProcessId @80}, threads from @256, 80 bytes each {KernelTime @0, UserTime @8, ClientId.UniqueThread @48,
 * ContextSwitches u32 @64, ThreadState u32 @68, WaitReason u32 @72} (Windows x64) */
void states(uint64_t now)
{
    if (!s_ntqsi) return;
    ULONG need = 0;
    LONG st = s_ntqsi(5, s_nt, s_ntcap, &need);
    if (st == (LONG)0xC0000004L) {   /* STATUS_INFO_LENGTH_MISMATCH: grow once, retry next time */
        free(s_nt); s_ntcap = need + (1u << 20); s_nt = (unsigned char*)malloc(s_ntcap);
        if (!s_nt) s_ntcap = 0;
        return;
    }
    if (st < 0) return;
    const ULONG_PTR pid = GetCurrentProcessId();
    for (size_t off = 0;;) {
        const unsigned char* p = s_nt + off;
        const ULONG next = *(const ULONG*)p, n = *(const ULONG*)(p + 4);
        if (*(const ULONG_PTR*)(p + 80) == pid) {
            for (ULONG i = 0; i < n; i++) {
                const unsigned char* t = p + 256 + (size_t)i * 80;
                const DWORD tid = (DWORD)*(const ULONG_PTR*)(t + 48);
                const unsigned idx = thread_index(tid);
                if (idx == ~0u) continue;
                if (s_nst == s_capst) { s_lostst++; continue; }
                s_st[s_nst++] = State{ now, idx, *(const ULONG*)(t + 68), *(const ULONG*)(t + 72),
                                       *(const ULONG*)(t + 64),
                                       *(const unsigned long long*)t + *(const unsigned long long*)(t + 8) };
            }
            return;
        }
        if (!next) return;
        off += next;
    }
}

void sample_running(uint64_t now)
{
    for (unsigned i = 0; i < s_nthr; i++) {
        Thr& t = s_thr[i];
        if (!t.h || t.dead) continue;
        ULONG64 c = 0;
        if (!QueryThreadCycleTime(t.h, &c)) { t.dead = true; continue; }
        /* did not run since the last tick: not touched. The threshold also drops the kernel APC our own
         * suspend runs on a waiting thread (a few thousand cycles), which would otherwise keep it "running". */
        if (c - t.last < s_mincyc) { t.last = c; continue; }
        t.last = c;
        if (s_nsamp == s_capsamp) { s_lostsamp++; continue; }
        CONTEXT ctx; ctx.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(t.h) == (DWORD)-1) { s_failed++; continue; }
        const BOOL ok = GetThreadContext(t.h, &ctx);
        ResumeThread(t.h);
        if (ok) s_samp[s_nsamp++] = Sample{ now, i, 0, ctx.Rip };
        else s_failed++;
    }
}

DWORD WINAPI sampler(void*)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    const uint64_t period = (uint64_t)f.QuadPart / (uint64_t)s_hz;
    uint64_t due = qpc();
    states(due);   /* fills the thread table */
    while (!s_stop) {
        due += period;
        const uint64_t now0 = qpc();
        if (due > now0 && timer) {
            LARGE_INTEGER rel; rel.QuadPart = -(LONGLONG)((due - now0) * 10000000ull / (uint64_t)f.QuadPart);
            if (rel.QuadPart == 0) rel.QuadPart = -1;
            SetWaitableTimer(timer, &rel, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 100);
        } else if (due + period < now0) { s_late++; due = now0; }
        const uint64_t now = qpc();
        if (s_ticks % (uint64_t)s_div == 0) states(now);
        sample_running(now);
        s_ticks++;
    }
    if (timer) CloseHandle(timer);
    return 0;
}

void write_files(void)
{
    char p[MAX_PATH + 32];
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    FILETIME a, b, k, u; ULONG64 sc = 0;
    GetThreadTimes(s_thread, &a, &b, &k, &u);
    QueryThreadCycleTime(s_thread, &sc);
    const double sampler_ms = ((((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) +
                               (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e4;
    snprintf(p, sizeof p, "%s\\profile_meta.txt", s_dir);
    if (FILE* o = fopen(p, "w")) {
        fprintf(o, "version 1\nqpc_hz %lld\nhz %d\nstate_div %d\nqpc_begin %llu\nqpc_end %llu\nticks %llu\nlate %llu\n",
                (long long)f.QuadPart, s_hz, s_div, (unsigned long long)s_qpc0, (unsigned long long)s_qpc1,
                (unsigned long long)s_ticks, (unsigned long long)s_late);
        fprintf(o, "samples %zu\nsamples_lost %zu\nsamples_failed %llu\nstates %zu\nstates_lost %zu\nframes %ld\n",
                s_nsamp, s_lostsamp, (unsigned long long)s_failed, s_nst, s_lostst, s_nframes);
        fprintf(o, "min_cycles %llu\n", (unsigned long long)s_mincyc);
        fprintf(o, "sampler_tid %lu\nsampler_cpu_ms %.1f\nsampler_cycles %llu\n", s_self, sampler_ms,
                (unsigned long long)sc);
        fclose(o);
    }
    snprintf(p, sizeof p, "%s\\profile_threads.csv", s_dir);
    if (FILE* o = fopen(p, "w")) {
        fprintf(o, "idx,tid,name,cycles_begin,cycles_end\n");
        for (unsigned i = 0; i < s_nthr; i++) {
            Thr& t = s_thr[i];
            ULONG64 c = t.last;
            if (t.h && !t.dead) QueryThreadCycleTime(t.h, &c);
            char n[200]; WideCharToMultiByte(CP_UTF8, 0, t.name, -1, n, sizeof n, nullptr, nullptr);
            for (char* q = n; *q; q++) if (*q == ',' || *q == '"' || *q == '\n') *q = ' ';
            fprintf(o, "%u,%lu,%s,%llu,%llu\n", i, t.tid, n, (unsigned long long)t.c0, (unsigned long long)c);
        }
        fclose(o);
    }
    snprintf(p, sizeof p, "%s\\profile_modules.csv", s_dir);
    if (FILE* o = fopen(p, "w")) {
        fprintf(o, "base,size,path\n");
        HMODULE mods[1024]; DWORD need = 0;
        if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) {
            for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 1024; i++) {
                MODULEINFO mi; char path[MAX_PATH] = "";
                if (!K32GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof mi)) continue;
                K32GetModuleFileNameExA(GetCurrentProcess(), mods[i], path, MAX_PATH);
                for (char* q = path; *q; q++) if (*q == ',') *q = ' ';
                fprintf(o, "0x%llX,%lu,%s\n", (unsigned long long)(uintptr_t)mi.lpBaseOfDll, mi.SizeOfImage, path);
            }
        }
        fclose(o);
    }
    snprintf(p, sizeof p, "%s\\profile_frames.csv", s_dir);
    if (FILE* o = fopen(p, "w")) {
        fprintf(o, "frame,qpc\n");
        const LONG n = s_nframes < MAX_FRAMES ? s_nframes : MAX_FRAMES;
        for (LONG i = 0; i < n; i++) fprintf(o, "%ld,%llu\n", i, (unsigned long long)s_frames[i]);
        fclose(o);
    }
    snprintf(p, sizeof p, "%s\\profile_states.csv", s_dir);
    if (FILE* o = fopen(p, "w")) {
        fprintf(o, "qpc,idx,state,wait_reason,ctx_switches,cpu_100ns\n");
        for (size_t i = 0; i < s_nst; i++) {
            const State& s = s_st[i];
            fprintf(o, "%llu,%u,%u,%u,%u,%llu\n", (unsigned long long)s.qpc, s.idx, s.state, s.reason, s.ctxsw,
                    (unsigned long long)s.cpu);
        }
        fclose(o);
    }
    snprintf(p, sizeof p, "%s\\profile_samples.bin", s_dir);
    if (FILE* o = fopen(p, "wb")) {
        const uint32_t hdr[4] = { 0x53504652u /* "RFPS" */, 1u, (uint32_t)sizeof(Sample), 0u };
        fwrite(hdr, sizeof hdr, 1, o);
        fwrite(s_samp, sizeof(Sample), s_nsamp, o);
        fclose(o);
    }
}
}  // namespace

extern "C" void rfom_profile_begin(const char* dir)
{
    if (s_on || s_thread || !dir || !*dir) return;
    const char* e = getenv("RFOM_PROFILE");
    if (!e || atoi(e) == 0) return;
    strncpy_s(s_dir, dir, _TRUNCATE);
    s_hz = env_int("RFOM_PROFILE_HZ", 1000, 100, 4000);
    s_div = env_int("RFOM_PROFILE_STATE_DIV", 40, 1, 1000);
    s_mincyc = (uint64_t)env_int("RFOM_PROFILE_MINCYC", 50000, 0, 100000000);
    s_ntqsi = (NtQSI)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation");
    s_getdesc = (GetDesc)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    const double secs = env_int("RFOM_PROFILE_MAX_S", 120, 5, 600);
    s_capsamp = (size_t)(secs * s_hz * 24);   /* ~24 running threads per tick at most */
    s_capst = (size_t)(secs * s_hz / s_div * (double)MAX_THR / 2);
    s_samp = (Sample*)malloc(s_capsamp * sizeof(Sample));
    s_st = (State*)malloc(s_capst * sizeof(State));
    s_frames = (uint64_t*)malloc(MAX_FRAMES * sizeof(uint64_t));
    s_ntcap = 4u << 20; s_nt = (unsigned char*)malloc(s_ntcap);
    if (!s_samp || !s_st || !s_frames || !s_nt) {
        free(s_samp); free(s_st); free(s_frames); free(s_nt);
        s_samp = nullptr; s_st = nullptr; s_frames = nullptr; s_nt = nullptr;
        fprintf(stderr, "[profile] out of memory, off\n");
        return;
    }
    s_nsamp = s_nst = s_lostsamp = s_lostst = 0; s_nframes = 0; s_nthr = 0;
    s_ticks = s_late = s_failed = 0; s_stop = 0;
    s_qpc0 = qpc();
    s_thread = CreateThread(nullptr, 1u << 20, sampler, nullptr, CREATE_SUSPENDED, &s_self);
    if (!s_thread) { fprintf(stderr, "[profile] no sampler thread, off\n"); return; }
    SetThreadDescription(s_thread, L"rfom profile");
    InterlockedExchange(&s_on, 1);
    ResumeThread(s_thread);
    fprintf(stderr, "[profile] sampling all threads at %d Hz, states every %d ticks -> %s\n", s_hz, s_div, s_dir);
}

extern "C" void rfom_profile_frame(void)
{
    if (!s_on) return;
    const LONG i = InterlockedIncrement(&s_nframes) - 1;
    if (i < MAX_FRAMES) s_frames[i] = qpc();
}

extern "C" void rfom_profile_end(void)
{
    if (!s_on) return;
    InterlockedExchange(&s_on, 0);
    s_qpc1 = qpc();
    s_stop = 1;
    WaitForSingleObject(s_thread, INFINITE);
    write_files();
    CloseHandle(s_thread); s_thread = nullptr;
    for (unsigned i = 0; i < s_nthr; i++) if (s_thr[i].h) CloseHandle(s_thr[i].h);
    s_nthr = 0;
    free(s_samp); free(s_st); free(s_frames); free(s_nt);
    s_samp = nullptr; s_st = nullptr; s_frames = nullptr; s_nt = nullptr;
    fprintf(stderr, "[profile] written to %s\n", s_dir);
}
