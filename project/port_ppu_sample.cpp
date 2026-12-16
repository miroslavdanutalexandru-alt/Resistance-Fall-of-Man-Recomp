/*
 * port_ppu_sample.cpp -- PORT_PPU_SAMPLE=1, the main PPU thread sampling profiler (see port_ppu_sample.h).
 *
 * Threads
 *   sampler  THREAD_PRIORITY_HIGHEST, wakes every PORT_PPU_SAMPLE_US (1000,
 *            250..20000) on a high-resolution waitable timer. Between
 *            SuspendThread and ResumeThread it only calls GetThreadContext and
 *            copies at most 4 KB of committed stack ([Rsp, StackBase), SEH-
 *            guarded) into a static buffer: it never allocates, locks or prints
 *            while the target is stopped, so a target stopped inside the heap,
 *            loader or CRT lock cannot block it. Classification (binary search
 *            in the prebuilt host->guest map, .pdata lookup) runs after the
 *            resume and only touches arrays allocated before sampling started.
 *            Every PORT_PPU_SAMPLE_SEC (30) s it drops to BELOW_NORMAL, writes
 *            the window line and the report file (DbgHelp, allocation), and
 *            goes back; the target runs normally meanwhile.
 *   frame    the game's frame-loop thread calls port_ppu_sample_frame(); the
 *            first call reads the env and, if on, starts the sampler on itself.
 *
 * A sample is "wait" when the thread ran less than ~50k cycles (~15 us) since
 * the previous one (QueryThreadCycleTime), i.e. it sat blocked in the kernel
 * for the whole interval; otherwise "run". The first sample of a wait still
 * reads "run" (the thread ran before it blocked), so a wait of a few ms shows
 * partly as run; the function names are what matter there.
 *
 * Environment
 *   PORT_PPU_SAMPLE=1             on (unset / 0: off, nothing logged)
 *   PORT_PPU_SAMPLE_US=<us>       sampling period (default 1000)
 *   PORT_PPU_SAMPLE_SEC=<s>       window line + report file period (default 30, 5..600)
 *
 * Caveat: lifted functions that the linker folded (ICF; off in the ports'
 * link) or that tail-call (musttail) are attributed to the function whose code
 * ran. A hot one-line stub name means "some trivial function", not a finding.
 */
#include "port_ppu_sample.h"

#ifndef _WIN32
extern "C" {
volatile int g_port_ppu_sample_state = -1;
void port_ppu_sample_frame_slow(void) {}
void port_ppu_sample_report(void*, int) {}
}
#else

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <dbghelp.h>
#include <timeapi.h>
#include "port_dbghelp_lock.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

extern "C" volatile int g_port_ppu_sample_state = 0;

/* host -> guest: the lifted PPU table (recompiled/ppu_recomp.h layout) and the SPU registry */
struct port_pps_func_entry { uint64_t addr; void* func; const char* name; };
extern "C" const port_pps_func_entry function_table[];
extern "C" const uint64_t function_table_count;
extern "C" uint32_t spu_registry_size(void);
extern "C" int spu_registry_entry(uint32_t i, void** host, uint32_t* ls_addr);
extern "C" volatile int g_ps3_host_paused;

namespace {

constexpr size_t   PPS_STK        = 4096;
constexpr uint32_t PPS_HOST_SLOTS = 1u << 16;
constexpr ULONG64  PPS_WAIT_CYC   = 50000;

struct pps_ge { uintptr_t h; uint32_t g; uint32_t spu; };
std::vector<pps_ge> s_map;               /* sorted by h; read-only once sampling runs */
uintptr_t s_map_lo, s_map_hi, s_exe_lo, s_exe_hi;

/* per guest entry, indexed like s_map */
uint32_t* s_self_run; uint32_t* s_self_blk;
uint32_t* s_attr_run; uint32_t* s_attr_blk;
uint32_t* s_win;
/* host RIPs, open addressing (key 0 = empty) */
uint64_t* s_hkey; uint32_t* s_hrun; uint32_t* s_hblk;

uint64_t s_total, s_run, s_blk, s_paused, s_failed, s_host_noguest_run, s_host_noguest_blk, s_host_full;
uint64_t s_win_total, s_win_noguest;
uint64_t s_susp_ns, s_susp_max_ns;
LARGE_INTEGER s_qpf;

HANDLE s_target, s_thread;
const NT_TIB* s_tib;
DWORD s_target_tid;
unsigned s_period_us = 1000, s_win_sec = 30;
volatile LONG s_stop, s_reported, s_in_report;
/* Held while a report is built (s_names / DbgHelp state). The exit paths only try it:
 * a sampler that is still reporting (or died holding it) means no final report;
 * the periodic file already has the data. */
SRWLOCK s_report_lock = SRWLOCK_INIT;
ULONGLONG s_t0_ms;
wchar_t s_file[MAX_PATH];

alignas(16) uint8_t s_stk[PPS_STK];
alignas(16) CONTEXT s_ctx;

int64_t qpc() { LARGE_INTEGER q; QueryPerformanceCounter(&q); return q.QuadPart; }

/* ---- host -> guest ---------------------------------------------------------- */

void pps_build_map()
{
    for (uint64_t k = 0; k < function_table_count; k++)
        if (function_table[k].func) s_map.push_back({ (uintptr_t)function_table[k].func, (uint32_t)function_table[k].addr, 0 });
    const uint32_t ns = spu_registry_size();
    for (uint32_t k = 0; k < ns; k++) {
        void* host = NULL; uint32_t ls = 0;
        if (spu_registry_entry(k, &host, &ls) && host) s_map.push_back({ (uintptr_t)host, ls, 1 });
    }
    std::sort(s_map.begin(), s_map.end(), [](const pps_ge& a, const pps_ge& b) { return a.h < b.h; });
    if (!s_map.empty()) { s_map_lo = s_map.front().h; s_map_hi = s_map.back().h + 0x20000; }
}

/* index into s_map of the lifted function containing pc, or -1. [entry, next
 * entry) bounds it; .pdata (exact function starts) rejects host code that sits
 * after a lifted function in the image (runtime, CRT). */
long pps_guest(uintptr_t pc)
{
    if (pc < s_map_lo || pc >= s_map_hi) return -1;
    auto it = std::upper_bound(s_map.begin(), s_map.end(), pc, [](uintptr_t v, const pps_ge& e) { return v < e.h; });
    if (it == s_map.begin()) return -1;
    const pps_ge& g = *(it - 1);
    const uintptr_t next = it != s_map.end() ? it->h : g.h + 0x20000;
    if (pc >= next) return -1;
    DWORD64 img = 0;
    const RUNTIME_FUNCTION* rf = RtlLookupFunctionEntry((DWORD64)pc, &img, NULL);
    if (rf && (uintptr_t)(img + rf->BeginAddress) > g.h) return -1;
    return (long)(it - 1 - s_map.begin());
}

/* v is a plausible return address: the bytes before it are a call */
bool pps_after_call(uintptr_t v)
{
    if (v < s_exe_lo + 8 || v >= s_exe_hi) return false;
    __try {
        const uint8_t* p = (const uint8_t*)v;
        if (p[-5] == 0xE8) return true;                                     /* call rel32 */
        if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) return true;           /* call reg */
        if (p[-3] == 0xFF && ((p[-2] & 0xF8) == 0x50 || (p[-2] & 0xF8) == 0x10)) return true;   /* call [reg+d8] / [sib] */
        if (p[-6] == 0xFF && (p[-5] == 0x15 || (p[-5] & 0xF8) == 0x90)) return true;           /* call [rip+d32] / [reg+d32] */
        if (p[-7] == 0xFF && (p[-6] == 0x94 || p[-6] == 0x54)) return true;                    /* call [sib+d32] */
        if (p[-4] == 0xFF && p[-3] == 0x54) return true;                                       /* call [sib+d8] */
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

/* nearest guest return address on the copied stack */
long pps_guest_frame(size_t len)
{
    const uint64_t* s = (const uint64_t*)s_stk;
    for (size_t i = 0; i < len / 8; i++) {
        const uintptr_t v = (uintptr_t)s[i];
        if (v < s_map_lo || v >= s_map_hi) continue;
        const long g = pps_guest(v - 1);
        if (g >= 0 && pps_after_call(v)) return g;
    }
    return -1;
}

void pps_host_hit(uint64_t rip, int blk)
{
    uint32_t i = (uint32_t)((rip * 0x9E3779B97F4A7C15ull) >> 48) & (PPS_HOST_SLOTS - 1);
    for (uint32_t n = 0; n < 64; n++, i = (i + 1) & (PPS_HOST_SLOTS - 1)) {
        if (s_hkey[i] == rip || !s_hkey[i]) {
            s_hkey[i] = rip;
            if (blk) s_hblk[i]++; else s_hrun[i]++;
            return;
        }
    }
    s_host_full++;
}

/* ---- sampler -------------------------------------------------------------------- */

__declspec(noinline) size_t pps_copy_stack(uintptr_t rsp)
{
    size_t len = 0;
    __try {
        const uintptr_t base = (uintptr_t)*(void* volatile*)&s_tib->StackBase;
        const uintptr_t lim = (uintptr_t)*(void* volatile*)&s_tib->StackLimit;
        if (rsp >= lim && rsp < base) {
            len = base - rsp;
            if (len > PPS_STK) len = PPS_STK;
            len &= ~(size_t)7;
            const volatile uint64_t* s = (const volatile uint64_t*)rsp;
            uint64_t* d = (uint64_t*)s_stk;
            for (size_t i = 0; i < len / 8; i++) d[i] = s[i];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        len = 0;
    }
    return len;
}

ULONG64 s_cyc_last; int s_have_cyc;

void pps_sample()
{
    if (g_ps3_host_paused) { s_paused++; s_have_cyc = 0; return; }
    ULONG64 cyc = 0;
    const BOOL cok = QueryThreadCycleTime(s_target, &cyc);
    const int blk = cok && s_have_cyc && cyc - s_cyc_last < PPS_WAIT_CYC;
    if (SuspendThread(s_target) == (DWORD)-1) { s_failed++; return; }
    const int64_t t0 = qpc();
    s_ctx.ContextFlags = CONTEXT_CONTROL;
    const BOOL ok = GetThreadContext(s_target, &s_ctx);
    size_t len = 0;
    if (ok) len = pps_copy_stack((uintptr_t)s_ctx.Rsp);
    ResumeThread(s_target);
    const uint64_t ns = (uint64_t)((double)(qpc() - t0) * 1e9 / (double)s_qpf.QuadPart);
    s_susp_ns += ns; if (ns > s_susp_max_ns) s_susp_max_ns = ns;
    /* the suspend itself runs on the target (an APC): not the next interval's work */
    s_have_cyc = QueryThreadCycleTime(s_target, &s_cyc_last) ? 1 : 0;
    if (!ok) { s_failed++; return; }
    s_total++; s_win_total++;
    if (blk) s_blk++; else s_run++;
    const uintptr_t rip = (uintptr_t)s_ctx.Rip;
    long g = pps_guest(rip);
    if (g >= 0) {
        if (blk) s_self_blk[g]++; else s_self_run[g]++;
    } else {
        pps_host_hit(rip, blk);
        g = pps_guest_frame(len);
    }
    if (g >= 0) { if (blk) s_attr_blk[g]++; else s_attr_run[g]++; s_win[g]++; }
    else { if (blk) s_host_noguest_blk++; else s_host_noguest_run++; s_win_noguest++; }
}

/* ---- symbols ----------------------------------------------------------------------- */

typedef DWORD   (WINAPI* sso_t)(DWORD);
typedef DWORD   (WINAPI* sgo_t)(void);
typedef BOOL    (WINAPI* siw_t)(HANDLE, PCWSTR, BOOL);
typedef DWORD64 (WINAPI* slm_t)(HANDLE, HANDLE, PCWSTR, PCWSTR, DWORD64, DWORD, PMODLOAD_DATA, DWORD);
typedef BOOL    (WINAPI* sfa_t)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
HANDLE const s_symh = (HANDLE)(uintptr_t)0x50505353;   /* our own DbgHelp session */
slm_t s_slm; sfa_t s_sfa;
int s_sym_ok = -1;
std::vector<uintptr_t> s_sym_mods;
std::unordered_map<uint64_t, std::string> s_names;     /* host RIP -> function name */

void pps_sym_init()
{
    if (s_sym_ok >= 0) return;
    s_sym_ok = 0;
    HMODULE dh = LoadLibraryW(L"dbghelp.dll");
    if (!dh) return;
    if (g_port_dbghelp_report) { s_sym_ok = -1; return; }
    sso_t sso = (sso_t)GetProcAddress(dh, "SymSetOptions");
    sgo_t sgo = (sgo_t)GetProcAddress(dh, "SymGetOptions");
    siw_t siw = (siw_t)GetProcAddress(dh, "SymInitializeW");
    s_slm = (slm_t)GetProcAddress(dh, "SymLoadModuleExW");
    s_sfa = (sfa_t)GetProcAddress(dh, "SymFromAddr");
    if (!sso || !sgo || !siw || !s_slm || !s_sfa) return;
    wchar_t dir[MAX_PATH];
    if (!GetModuleFileNameW(NULL, dir, MAX_PATH)) dir[0] = 0;
    if (wchar_t* sl = wcsrchr(dir, L'\\')) *sl = 0;
    port_dbghelp_lock();
    if (g_port_dbghelp_report) s_sym_ok = -1;
    else {
        sso(sgo() | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
        s_sym_ok = siw(s_symh, dir, FALSE) ? 1 : 0;
    }
    port_dbghelp_unlock();
}

/* module+RVA of the function start (.pdata), no DbgHelp: safe at process detach */
std::string pps_modrva(uint64_t pc)
{
    char buf[MAX_PATH + 32];
    HMODULE m = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)pc, &m) || !m) {
        snprintf(buf, sizeof buf, "?%llX", (unsigned long long)pc);
        return buf;
    }
    DWORD64 img = 0;
    const RUNTIME_FUNCTION* rf = RtlLookupFunctionEntry((DWORD64)pc, &img, NULL);
    const uint64_t start = rf ? img + rf->BeginAddress : pc;
    wchar_t path[MAX_PATH]; char mod[MAX_PATH] = "?";
    if (GetModuleFileNameW(m, path, MAX_PATH)) {
        const wchar_t* bn = wcsrchr(path, L'\\');
        WideCharToMultiByte(CP_UTF8, 0, bn ? bn + 1 : path, -1, mod, sizeof mod, NULL, NULL);
    }
    snprintf(buf, sizeof buf, "%s+0x%llX", mod, (unsigned long long)(start - (uintptr_t)m));
    return buf;
}

std::string pps_host_name(uint64_t pc, bool dbghelp)
{
    auto it = s_names.find(pc);
    if (it != s_names.end()) return it->second;
    if (!dbghelp) return pps_modrva(pc);
    pps_sym_init();
    std::string r;
    bool cache = true;
    HMODULE m = NULL;
    if (s_sym_ok > 0 &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)pc, &m) && m) {
        alignas(8) uint8_t sb[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO* si = (SYMBOL_INFO*)sb;
        memset(sb, 0, sizeof sb);
        si->SizeOfStruct = sizeof(SYMBOL_INFO); si->MaxNameLen = 255;
        DWORD64 disp = 0;
        wchar_t path[MAX_PATH]; MODULEINFO mi = {};
        const bool need_mod = std::find(s_sym_mods.begin(), s_sym_mods.end(), (uintptr_t)m) == s_sym_mods.end();
        const bool have_info = need_mod && GetModuleFileNameW(m, path, MAX_PATH) &&
                               K32GetModuleInformation(GetCurrentProcess(), m, &mi, sizeof mi);
        bool found = false;
        port_dbghelp_lock();
        if (g_port_dbghelp_report) cache = false;
        else {
            if (need_mod) {
                s_sym_mods.push_back((uintptr_t)m);
                if (have_info) s_slm(s_symh, NULL, path, NULL, (DWORD64)(uintptr_t)m, mi.SizeOfImage, NULL, 0);
            }
            found = s_sfa(s_symh, pc, &disp, si) && si->Name[0];
        }
        port_dbghelp_unlock();
        if (found) r.assign(si->Name, si->NameLen < 255 ? si->NameLen : 255);
    }
    if (r.empty()) r = pps_modrva(pc);
    if (cache) s_names.emplace(pc, r);
    return r;
}

std::string pps_guest_name(size_t i)
{
    char b[32];
    if (s_map[i].spu) snprintf(b, sizeof b, "spu_%05X", s_map[i].g);
    else snprintf(b, sizeof b, "func_%08X", s_map[i].g);
    return b;
}

/* ---- report ------------------------------------------------------------------------- */

struct pps_row { std::string name; uint64_t run, blk; };

void pps_top(std::string& out, std::vector<pps_row>& rows, int top, uint64_t total, const char* title)
{
    std::sort(rows.begin(), rows.end(), [](const pps_row& a, const pps_row& b) {
        return a.run + a.blk != b.run + b.blk ? a.run + a.blk > b.run + b.blk : a.name < b.name; });
    char line[512];
    snprintf(line, sizeof line, "[ppu-sample] %s (%% of all samples: total, run, wait):\n", title);
    out += line;
    const double d = total ? 100.0 / (double)total : 0.0;
    for (int i = 0; i < top && i < (int)rows.size(); i++) {
        const pps_row& r = rows[i];
        snprintf(line, sizeof line, "[ppu-sample] %2d %6.2f%% %6.2f%% %6.2f%%  %s\n", i + 1,
                 (double)(r.run + r.blk) * d, (double)r.run * d, (double)r.blk * d, r.name.c_str());
        out += line;
    }
}

std::string pps_build_report(int top, bool dbghelp)
{
    std::string out;
    char line[512];
    const uint64_t tot = s_total;
    const double secs = (double)(GetTickCount64() - s_t0_ms) / 1000.0;
    uint64_t gself = 0;
    for (size_t i = 0; i < s_map.size(); i++) gself += s_self_run[i] + s_self_blk[i];
    snprintf(line, sizeof line,
             "[ppu-sample] main thread (tid %lu): %llu samples in %.1f s, every %u us | run %.1f%%, wait %.1f%% (ran < 15 us in the interval)"
             " | self in lifted guest code %.1f%%, host code %.1f%% | paused (not counted) %llu, failed %llu, host table full %llu"
             " | stop cost avg %.1f us, max %.1f us\n",
             s_target_tid, (unsigned long long)tot, secs, s_period_us,
             tot ? 100.0 * (double)s_run / (double)tot : 0.0, tot ? 100.0 * (double)s_blk / (double)tot : 0.0,
             tot ? 100.0 * (double)gself / (double)tot : 0.0, tot ? 100.0 * (double)(tot - gself) / (double)tot : 0.0,
             (unsigned long long)s_paused, (unsigned long long)s_failed, (unsigned long long)s_host_full,
             tot ? (double)s_susp_ns / (double)tot / 1000.0 : 0.0, (double)s_susp_max_ns / 1000.0);
    out += line;

    std::vector<pps_row> rows;
    for (size_t i = 0; i < s_map.size(); i++)
        if (s_self_run[i] || s_self_blk[i]) rows.push_back({ pps_guest_name(i), s_self_run[i], s_self_blk[i] });
    {
        std::unordered_map<std::string, size_t> idx;
        for (uint32_t i = 0; i < PPS_HOST_SLOTS; i++) {
            if (!s_hkey[i]) continue;
            const std::string n = pps_host_name(s_hkey[i], dbghelp);
            auto it = idx.find(n);
            if (it == idx.end()) { idx.emplace(n, rows.size()); rows.push_back({ n, s_hrun[i], s_hblk[i] }); }
            else { rows[it->second].run += s_hrun[i]; rows[it->second].blk += s_hblk[i]; }
        }
    }
    pps_top(out, rows, top, tot, "top functions by self time (func_/spu_ = lifted game code, others = host)");

    rows.clear();
    for (size_t i = 0; i < s_map.size(); i++)
        if (s_attr_run[i] || s_attr_blk[i]) rows.push_back({ pps_guest_name(i), s_attr_run[i], s_attr_blk[i] });
    if (s_host_noguest_run || s_host_noguest_blk)
        rows.push_back({ "(host code, no game function on the stack)", s_host_noguest_run, s_host_noguest_blk });
    pps_top(out, rows, top, tot, "top game functions incl. the host calls they made (nearest game return address)");
    return out;
}

void pps_write_file(const std::string& s)
{
    if (!s_file[0]) return;
    HANDLE f = CreateFileW(s_file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    WriteFile(f, s.data(), (DWORD)s.size(), &wr, NULL);
    CloseHandle(f);
}

void pps_window_line()
{
    std::vector<std::pair<uint32_t, size_t>> top;
    for (size_t i = 0; i < s_map.size(); i++) if (s_win[i]) top.push_back({ s_win[i], i });
    std::partial_sort(top.begin(), top.begin() + (top.size() < 5 ? top.size() : 5), top.end(),
                      [](const std::pair<uint32_t, size_t>& a, const std::pair<uint32_t, size_t>& b) { return a.first > b.first; });
    std::string l;
    char b[96];
    snprintf(b, sizeof b, "[ppu-sample] %.0f s, last %u s, %llu samples:", (double)(GetTickCount64() - s_t0_ms) / 1000.0,
             s_win_sec, (unsigned long long)s_win_total);
    l += b;
    const double d = s_win_total ? 100.0 / (double)s_win_total : 0.0;
    for (size_t k = 0; k < top.size() && k < 5; k++) {
        snprintf(b, sizeof b, " %s %.1f%%,", pps_guest_name(top[k].second).c_str(), (double)top[k].first * d);
        l += b;
    }
    snprintf(b, sizeof b, " no game function %.1f%%\n", (double)s_win_noguest * d);
    l += b;
    fputs(l.c_str(), stderr);
    fflush(stderr);
    memset(s_win, 0, s_map.size() * sizeof(uint32_t));
    s_win_total = s_win_noguest = 0;
}

DWORD WINAPI pps_thread(LPVOID)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!tm) { timeBeginPeriod(1); }
    ULONGLONG next_win = GetTickCount64() + (ULONGLONG)s_win_sec * 1000;
    while (!s_stop) {
        if (tm) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)s_period_us * 10;
            if (SetWaitableTimer(tm, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(tm, INFINITE);
            else Sleep(1);
        } else Sleep(s_period_us >= 2000 ? s_period_us / 1000 : 1);
        if (s_stop) break;
        pps_sample();
        if (GetTickCount64() >= next_win) {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            AcquireSRWLockExclusive(&s_report_lock);
            InterlockedExchange(&s_in_report, 1);
            pps_window_line();
            pps_write_file(pps_build_report(50, true));
            InterlockedExchange(&s_in_report, 0);
            ReleaseSRWLockExclusive(&s_report_lock);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            next_win = GetTickCount64() + (ULONGLONG)s_win_sec * 1000;
        }
    }
    if (tm) CloseHandle(tm); else timeEndPeriod(1);
    return 0;
}

void pps_final(bool dbghelp)
{
    if (g_port_ppu_sample_state != 1 || s_reported) return;
    if (!TryAcquireSRWLockExclusive(&s_report_lock)) return;
    if (InterlockedExchange(&s_reported, 1)) { ReleaseSRWLockExclusive(&s_report_lock); return; }
    const std::string r = pps_build_report(50, dbghelp);
    pps_write_file(r);
    ReleaseSRWLockExclusive(&s_report_lock);
    HANDLE e = GetStdHandle(STD_ERROR_HANDLE);
    if (e && e != INVALID_HANDLE_VALUE) { DWORD wr; WriteFile(e, r.data(), (DWORD)r.size(), &wr, NULL); }
}

void __cdecl pps_atexit()
{
    if (g_port_ppu_sample_state != 1) return;
    InterlockedExchange(&s_stop, 1);
    /* Timed out = the sampler is still running (most likely in a periodic report,
     * which can take seconds on the first PDB load): no final report then, since it
     * would share the name cache and DbgHelp with it. */
    if (s_thread && WaitForSingleObject(s_thread, 2000) != WAIT_OBJECT_0) return;
    fflush(stderr);
    pps_final(true);
}

/* ExitProcess skips atexit: a TLS callback still runs at DLL_PROCESS_DETACH. The
 * sampler is gone by then; no DbgHelp under the loader lock (names cached by the
 * periodic report, the rest as module+RVA). Skipped if the sampler was killed
 * in the middle of a report (it may have held the heap lock). */
void NTAPI pps_tls(PVOID, DWORD reason, PVOID)
{
    if (reason != DLL_PROCESS_DETACH || g_port_ppu_sample_state != 1 || s_in_report) return;
    pps_final(false);
}

} /* namespace */

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dbghelp.lib")
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:port_ppu_sample_tls_cb")
#pragma const_seg(".CRT$XLF")
extern "C" const PIMAGE_TLS_CALLBACK port_ppu_sample_tls_cb = pps_tls;
#pragma const_seg()

extern "C" void port_ppu_sample_report(void* file, int top)
{
    if (g_port_ppu_sample_state != 1) return;
    AcquireSRWLockExclusive(&s_report_lock);
    const std::string r = pps_build_report(top, true);
    ReleaseSRWLockExclusive(&s_report_lock);
    fputs(r.c_str(), file ? (FILE*)file : stderr);
}

extern "C" void (*volatile g_spu_job_begin_hook)(int img);   /* spu_channels.c sjp_begin */
static int s_spu_img = -1;
static volatile LONG s_spu_claimed;
static void pps_start(void);
static void pps_spu_hook(int img)
{
    if (img != s_spu_img || s_spu_claimed || InterlockedExchange(&s_spu_claimed, 1)) return;
    g_spu_job_begin_hook = NULL;
    fprintf(stderr, "[ppu-sample] SPU job image %d: sampling its thread (the report says \"main thread\")\n", img);
    pps_start();
}
extern "C" void (*volatile g_rsx_sample_hook)(int which);   /* rsx_d3d12_backend.c */
static int s_rsx_which = 0;
static volatile LONG s_rsx_claimed;
static void pps_rsx_hook(int which)
{
    if (which != s_rsx_which || s_rsx_claimed || InterlockedExchange(&s_rsx_claimed, 1)) return;
    g_rsx_sample_hook = NULL;
    fprintf(stderr, "[ppu-sample] RSX %s thread: sampling it (the report says \"main thread\")\n",
            which == 1 ? "FIFO walker" : "render");
    pps_start();
}
extern "C" void port_ppu_sample_frame_slow(void)
{
    const char* e = getenv("PORT_PPU_SAMPLE");
    if (!(e && *e && atoi(e) > 0)) { g_port_ppu_sample_state = -1; return; }
    g_port_ppu_sample_state = -1;   /* until everything below succeeded */
    { const char* p = getenv("PORT_PPU_SAMPLE_US");
      if (p && atoi(p) > 0) { int v = atoi(p); s_period_us = (unsigned)(v < 250 ? 250 : v > 20000 ? 20000 : v); } }
    { const char* p = getenv("PORT_PPU_SAMPLE_SEC");
      if (p && atoi(p) > 0) { int v = atoi(p); s_win_sec = (unsigned)(v < 5 ? 5 : v > 600 ? 600 : v); } }
    /* PORT_PPU_SAMPLE_SPU_IMG=<n>: sample the host thread that first runs SPU job image n
       (needs SPU_JOB_TIMING=1, which calls the hook) instead of the frame thread. */
    { const char* p = getenv("PORT_PPU_SAMPLE_SPU_IMG");
      if (p && *p) { s_spu_img = atoi(p); g_spu_job_begin_hook = pps_spu_hook;
                     fprintf(stderr, "[ppu-sample] waiting for SPU job image %d (SPU_JOB_TIMING=1 needed)\n", s_spu_img);
                     return; } }
    /* PORT_PPU_SAMPLE_RSX=1: sample the RSX FIFO walker thread, 2: the render thread. */
    { const char* p = getenv("PORT_PPU_SAMPLE_RSX");
      if (p && (atoi(p) == 1 || atoi(p) == 2)) { s_rsx_which = atoi(p); g_rsx_sample_hook = pps_rsx_hook;
                     fprintf(stderr, "[ppu-sample] waiting for the RSX %s thread\n", s_rsx_which == 1 ? "walker" : "render");
                     return; } }
    pps_start();
}

static void pps_start(void)
{
    QueryPerformanceFrequency(&s_qpf);
    {
        const uint8_t* b = (const uint8_t*)GetModuleHandleW(NULL);
        const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
        s_exe_lo = (uintptr_t)b; s_exe_hi = s_exe_lo + nt->OptionalHeader.SizeOfImage;
    }
    pps_build_map();
    const size_t n = s_map.size() ? s_map.size() : 1;
    uint32_t* g = (uint32_t*)calloc(n * 5, sizeof(uint32_t));
    s_hkey = (uint64_t*)calloc(PPS_HOST_SLOTS, sizeof(uint64_t));
    s_hrun = (uint32_t*)calloc(PPS_HOST_SLOTS, sizeof(uint32_t));
    s_hblk = (uint32_t*)calloc(PPS_HOST_SLOTS, sizeof(uint32_t));
    if (!g || !s_hkey || !s_hrun || !s_hblk) { fprintf(stderr, "[ppu-sample] out of memory, off\n"); return; }
    s_self_run = g; s_self_blk = g + n; s_attr_run = g + 2 * n; s_attr_blk = g + 3 * n; s_win = g + 4 * n;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_target,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
        fprintf(stderr, "[ppu-sample] DuplicateHandle failed (%lu), off\n", GetLastError());
        return;
    }
    s_tib = (const NT_TIB*)NtCurrentTeb();
    s_target_tid = GetCurrentThreadId();
    {   /* <exe dir>\..\logs\ppu_sample_<exe>.txt */
        wchar_t exe[MAX_PATH], dir[MAX_PATH], up[MAX_PATH];
        if (GetModuleFileNameW(NULL, exe, MAX_PATH)) {
            wcscpy(dir, exe);
            wchar_t* sl = wcsrchr(dir, L'\\'); if (sl) *sl = 0;
            const wchar_t* bn = sl ? exe + (sl - dir) + 1 : exe;
            wchar_t stem[MAX_PATH]; wcscpy(stem, bn);
            if (wchar_t* dot = wcsrchr(stem, L'.')) *dot = 0;
            _snwprintf(up, MAX_PATH, L"%s\\..\\logs", dir); up[MAX_PATH - 1] = 0;
            wchar_t logs[MAX_PATH];
            if (!GetFullPathNameW(up, MAX_PATH, logs, NULL)) wcscpy(logs, up);
            CreateDirectoryW(logs, NULL);
            _snwprintf(s_file, MAX_PATH, L"%s\\ppu_sample_%s.txt", logs, stem); s_file[MAX_PATH - 1] = 0;
        }
    }
    s_t0_ms = GetTickCount64();
    g_port_ppu_sample_state = 1;
    atexit(pps_atexit);
    s_thread = CreateThread(NULL, 256 * 1024, pps_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!s_thread) { g_port_ppu_sample_state = -1; fprintf(stderr, "[ppu-sample] no sampler thread, off\n"); return; }
    fprintf(stderr, "[ppu-sample] on (PORT_PPU_SAMPLE=1): main thread tid %lu every %u us, %zu lifted functions mapped;"
                    " top 50 at exit, a window line every %u s, report file logs\\ppu_sample_*.txt\n",
            s_target_tid, s_period_us, s_map.size(), s_win_sec);
}

#endif /* _WIN32 */
