/*
 * ps3recomp game project -- game-specific hooks and overrides.
 *
 * main.cpp is the runner and is game-agnostic. This file is where a port puts
 * everything that is not: the PRX loading hook it must answer, overrides for
 * firmware functions the HLE library gets wrong for this title, and patches
 * over recompiled code.
 *
 * It starts out as the empty version of all of that, which is what a game with
 * no lifted PRX and no overrides needs.
 */

#include "../ps3recomp/libs/video/rsx_featcov.h"   /* rsx_featcov_dump at exit */
extern "C" void port_ft_exit(void);   /* port_frametime.h: frametimes_*.txt (ExitProcess skips atexit) */
#include <cstdio>
#include <cstring>
#include <vector>
#include <mutex>
#include <algorithm>
#include <unordered_map>
#include <chrono>

#include "ps3emu/ps3types.h"
#include "ps3emu/error_codes.h"
#include "ps3emu/port_pc_extras.h"   /* Nintendo prompt names */

/* ---------------------------------------------------------------------------
 * PRX loading
 *
 * main.cpp calls this once, after the lifted function table is registered and
 * vm_base is live, before the game runs. A title that lifts a real system PRX
 * -- libsre, which is cellSpurs and cellSync -- loads its image into guest RAM
 * here and registers its exports. Most ports never need to: the HLE library
 * answers those modules instead.
 * -----------------------------------------------------------------------*/

/* ---------------------------------------------------------------------------
 * Resistance port: sys_game_process_exitspawn
 *
 * Fall of Man is two programs: EBOOT.BIN (front end / menus) exitspawns
 * /dev_bdvd/PS3_GAME/USRDIR/game.self to start a level, and game.self can
 * exitspawn back. Each is lifted into its own executable, so exitspawn starts
 * the other executable with the new process's argv/envp/data (handed over
 * through PS3_BOOT_PATH / PS3_ARGV / PS3_ENVP / PS3_EXITSPAWN_DATA, which the
 * runtime's loader places exactly as lv2 does) and this process exits.
 * -----------------------------------------------------------------------*/
#include "ppu_recomp.h"
#ifdef _WIN32
#include <windows.h>
#endif
#include <string>

extern "C" uint8_t* vm_base;
extern "C" int rsx_pso_cache_save(void);   /* ps3recomp/libs/video/rsx_pso_cache.c */
extern "C" void rsx_shader_record_flush(void);   /* rsx_d3d12_backend.c: PORT_SHADER_RECORD's last level line */
extern "C" void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));

static std::string guest_str(uint32_t ea)
{
    std::string r;
    if (!ea || !vm_base) return r;
    for (uint32_t i = 0; i < 1024; i++) { char c = (char)vm_base[ea + i]; if (!c) break; r += c; }
    return r;
}
static uint32_t guest_u32(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

#include <vector>
#include "rfom_seamless.inc"   /* one window across level loads */

static void hle_game_process_exitspawn(ppu_context* ctx)
{
#ifdef _WIN32
    /* Only one exitspawn may win: the guest can reach it from more than one
     * thread, and a second spawn started a second copy of the game. */
    static volatile LONG s_spawning = 0;
    if (InterlockedExchange(&s_spawning, 1) != 0) { for (;;) Sleep(1000); }
#endif
    const uint32_t path_ea = (uint32_t)ctx->gpr[3], argv_ea = (uint32_t)ctx->gpr[4];
    const uint32_t envp_ea = (uint32_t)ctx->gpr[5], data_ea = (uint32_t)ctx->gpr[6];
    uint32_t data_sz = (uint32_t)ctx->gpr[7];
    std::string path = guest_str(path_ea), args, envs;
    for (int i = 0; argv_ea && i < 30; i++) {
        uint32_t p = guest_u32(argv_ea + 4u * i); if (!p) break;
        if (!args.empty()) args += ';';
        args += guest_str(p);
    }
    for (int i = 0; envp_ea && i < 30; i++) {
        uint32_t p = guest_u32(envp_ea + 4u * i); if (!p) break;
        if (!envs.empty()) envs += ';';
        envs += guest_str(p);
    }
    fprintf(stderr, "[exitspawn] path=\"%s\" argv=\"%s\" envp=\"%s\" data=0x%08X size=0x%X prio=%d flags=0x%llX\n",
            path.c_str(), args.c_str(), envs.c_str(), data_ea, data_sz, (int)ctx->gpr[8],
            (unsigned long long)ctx->gpr[9]);
    fflush(stderr); fflush(stdout);
#ifdef _WIN32
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH);
    std::string root(exe);
    root = root.substr(0, root.find_last_of("\\/"));      /* ...\build or ...\build_game */
    root = root.substr(0, root.find_last_of("\\/"));      /* ...\ResistancePort          */
    std::string lower = path; for (auto& c : lower) c = (char)tolower((unsigned char)c);
    std::string target_exe, target_elf;
    if (lower.find("game.self") != std::string::npos) {
        target_exe = root + "\\build_game\\ResistanceFoMGame.exe";
        target_elf = root + "\\game\\game.elf";
    } else if (lower.find("eboot.bin") != std::string::npos) {
        target_exe = root + "\\build\\ResistanceFoM.exe";
        target_elf = root + "\\game\\EBOOT.elf";
    } else {
        fprintf(stderr, "[exitspawn] no executable for \"%s\" -- exiting\n", path.c_str());
        rsx_featcov_dump("exit");   /* [featcov] ExitProcess skips atexit */
        port_ft_exit();
#ifndef R1_NATIVE_CE_HOST
        rsx_shader_record_flush();
        rsx_pso_cache_save();
#endif
        fflush(stderr); ExitProcess(0);
    }
    {   /* both programs in one folder (a side-by-side test build such as build_feat\): use the sibling */
        std::string dir(exe); dir = dir.substr(0, dir.find_last_of("\\/"));
        const std::string sib = dir + target_exe.substr(target_exe.find_last_of("\\/"));
        if (_stricmp(sib.c_str(), target_exe.c_str()) && GetFileAttributesA(sib.c_str()) != INVALID_FILE_ATTRIBUTES) target_exe = sib;
    }
    std::string datafile;
    if (data_ea && data_sz) {
        if (data_sz > 0x1000) data_sz = 0x1000;
        datafile = root + "\\logs\\exitspawn_data.bin";
        FILE* f = fopen(datafile.c_str(), "wb");
        /* Always a whole 0x1000 block with the data at its START: the kernel
         * (RPCS3 sys_game exitspawn + _sys_process_exit2) hands the new process
         * exactly 0x1000 bytes at the stack top, so the title reads it from
         * top - 0x1000. Writing only data_sz bytes put it at top - data_sz,
         * and game.self booted as if from the XMB (intro movie, front end). */
        if (f) {
            static unsigned char blk[0x1000];
            memset(blk, 0, sizeof blk);
            memcpy(blk, vm_base + data_ea, data_sz);
            fwrite(blk, 1, sizeof blk, f); fclose(f);
        }
    }
    SetEnvironmentVariableA("PS3_BOOT_PATH", path.c_str());
    SetEnvironmentVariableA("PS3_ARGV", args.empty() ? NULL : args.c_str());
    SetEnvironmentVariableA("PS3_ENVP", envs.empty() ? NULL : envs.c_str());
    SetEnvironmentVariableA("PS3_EXITSPAWN_DATA", datafile.empty() ? NULL : datafile.c_str());
    /* CHILD_<NAME>=<v> in this process becomes <NAME>=<v> in the spawned one:
     * diagnostics meant only for game.self (frame captures by frame number). */
    { std::vector<std::pair<std::string, std::string>> kv;
      LPCH env = GetEnvironmentStringsA();
      for (LPCH e = env; e && *e; e += strlen(e) + 1)
          if (!strncmp(e, "CHILD_", 6)) {
              const char* eq = strchr(e + 6, '=');
              if (eq) kv.emplace_back(std::string(e + 6, (size_t)(eq - (e + 6))), std::string(eq + 1));
          }
      if (env) FreeEnvironmentStringsA(env);
      for (auto& p : kv) {
          SetEnvironmentVariableA(p.first.c_str(), p.second.c_str());
          fprintf(stderr, "[exitspawn] child env %s=%s\n", p.first.c_str(), p.second.c_str());
      } }
    /* this program's pipeline library (RSX_PSO_LIBRARY, rsx_pso_cache.c), before the child starts: the same
     * program spawned again would open the file and the rename over it would fail */
#ifndef R1_NATIVE_CE_HOST
    rsx_shader_record_flush();
    rsx_pso_cache_save();
#endif
    std::string cmd = "\"" + target_exe + "\" \"" + target_elf + "\"";
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si); si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
    ZeroMemory(&pi, sizeof pi);
    std::vector<char> cl(cmd.begin(), cmd.end()); cl.push_back(0);
    if (rfom_seamless_spawn(target_exe, cl, root, &si)) {
        /* started behind the cover window (rfom_seamless.inc) */
    } else if (CreateProcessA(target_exe.c_str(), cl.data(), NULL, NULL, TRUE, 0, NULL, root.c_str(), &si, &pi)) {
        fprintf(stderr, "[exitspawn] started %s\n", target_exe.c_str());
        fflush(stderr);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        fprintf(stderr, "[exitspawn] FAILED to start %s (error %lu)\n", target_exe.c_str(), GetLastError());
        fflush(stderr);
    }
    rsx_featcov_dump("exit");
    port_ft_exit();   /* the frame-time report of this program, before the next one starts over */
    ExitProcess(0);
#else
    exit(0);
#endif
}

/* The toolkit's live debug console + hang watchdog (from runtime/ppu/tests/
 * boot_main.cpp, which the template runner does not include):
 *   PS3_DEBUG=<file>  write a command (threads / stat / hle / mem <hex> [len])
 *                     into <file>; the answer is appended to <file>.out
 *   WATCHDOG_AT=a,b   dump every thread's stack at a and b seconds */
#include <cstdarg>
extern "C" void rfom_freecam_input(double, double, double, double, double);   /* rfom_freecam.inc */
extern "C" void rfom_photo_toggle_request(void);   /* rfom_pcextra.cpp */
extern "C" void port_bench_shot(const wchar_t* path);   /* rsx_d3d12_backend.c */
#include "debugtools.inc"

/* Resistance port: PHYS_ABANDON (default on). The physics job waits print
 * "Physics SPU ... Timed Out!" and then wait forever for a job that will
 * never finish (its SPU input is corrupt). Abandoning the batch keeps the
 * game running; that frame's physics results are dropped. PHYS_ABANDON=0
 * restores the original wait. */
extern "C" void spu_phys_trace_dump(const char* path);
extern "C" int rfom_phys_abandon(const char* where)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("PHYS_ABANDON"); en = e ? atoi(e) : 1; }
    if (!en) return 0;
    static long n = 0;
    if (++n <= 20 || (n % 100) == 0)
        fprintf(stderr, "[phys-abandon] %s: job batch timed out -- abandoned (%ld so far)\n", where, n);
    /* v83 diag: the first 3 timeouts dump the global physics/job DMA trace */
    if (n <= 3) {
        char fn[64]; snprintf(fn, sizeof fn, "logs/phys_timeout_%ld.txt", n);
        spu_phys_trace_dump(fn);
        fprintf(stderr, "[phys-trace] dumped %s (%s)\n", fn, where);
    }
    return 1;
}
/* Resistance port (v84): atomic WWS job-list reset.
 *
 * The job library's list reset (func_0052904C / func_0052A4D0 / func_0052A564)
 * writes the 128-byte list line with plain stores, header first: slots = FFFF,
 * header {A, B} = 0, then entries[0..11] = 0. A policy module polling the list
 * claims entry B whenever its command is nonzero -- it does not check A. Here
 * every one of those stores goes through the lock-line slow path (the PM
 * holds a reservation on the line), so between "header = 0" and "entry 0 = 0"
 * there is room for a GETLLAR: the PM sees B = 0 with the PREVIOUS batch's
 * entry 0 still in place, claims it, and runs the solver on inputs that are
 * not ready yet. That job never finishes -> "Physics SPU Solver Timed Out",
 * the static-sound freeze. On hardware the stores gather in the PPU's L2 and
 * reach the line together. This does the same: the whole line in one
 * lock-line critical section. JOBLIST_ATOMIC=0 restores the original order. */
extern "C" void spu_coh_notify_write(uint32_t ea);
extern "C" void spu_phys_trace_raw(uint32_t spu, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size, const uint32_t* d);
extern "C" int  spu_coh_is_reserved(uint32_t addr);
extern "C" void spu_lockline_lock(void);
extern "C" void spu_lockline_unlock(void);
extern "C" void rfom_joblist_reset(uint32_t list)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("JOBLIST_ATOMIC"); en = e ? atoi(e) : 1;
                  fprintf(stderr, "[joblist] atomic list reset %s\n", en ? "on" : "off (JOBLIST_ATOMIC=0)"); }
    if (!en) {
        vm_write16(list + 0x1E, 0xFFFF); vm_write16(list + 0x14, 0xFFFF);
        vm_write16(list + 0x12, 0);      vm_write16(list + 0x10, 0);
        vm_write16(list + 0x16, 0xFFFF); vm_write16(list + 0x18, 0xFFFF);
        vm_write16(list + 0x1A, 0xFFFF); vm_write16(list + 0x1C, 0xFFFF);
        for (int i = 0; i < 12; i++) vm_write64(list + 0x20 + i * 8, 0);
        return;
    }
    uint8_t* p = vm_base + list;
    spu_lockline_lock();
    memset(p + 0x10, 0x00, 4);      /* header: A = B = 0 */
    memset(p + 0x14, 0xFF, 12);     /* per-SPU slots idle */
    memset(p + 0x20, 0x00, 0x60);   /* entries 0..11 */
    if (spu_coh_is_reserved(list)) spu_coh_notify_write(list);
    spu_lockline_unlock();
    /* physics trace: spu=0xCD cmd 5E = an atomic list reset */
    uint32_t d[8] = { list, 0, 0, 0, 0, 0, 0, 0 };
    spu_phys_trace_raw(0xCD, 0x5E, 0, list, 0x80, d);
}


/* Resistance port: PS3_FTRACE spans for the game's synchronous SPU-job waits
 * (func_00070408: build a job chain, kick it, poll until done; func_000B7B8C:
 * poll a command job's status word). Recorded as SYSCALL spans with
 * a = 0x20000 | (tag & 0xFFFF), b = tag. */
#include "ps3emu/ps3_ftrace.h"
/* PORT_HITCH_LOG: SPU-job wait meters for the main thread (t_spin_meter is set
 * there only). s_spin_wait_ms: turns of the func_00050DA8 spin loops (below).
 * s_jw_ms: whole spans of the tagged synchronous job waits (also used for the
 * ftrace spans; a span can contain spin turns, so the two may overlap).
 * s_phys_wait_ms: func_001C9088, the physics job-list wait -- it polls with
 * mftb only (no spin delay), so neither meter above saw it; the time it spends
 * in func_001C8440 handling the results of a finished job is left out. */
static thread_local int t_spin_meter = 0;
static double s_spin_wait_ms = 0, s_phys_wait_ms = 0;
static const unsigned s_jw_tag[] = { 0xB7B8Cu, 0x70408u, 0x10A530u, 0x91CA0u, 0x1C05Cu };
static double s_jw_ms[sizeof s_jw_tag / sizeof s_jw_tag[0]];
#include "rfom_waitstat.h"   /* RFOM_WAITSTAT kind 2: the same spans in the benchmark summary */
extern "C" unsigned long long rfom_ftw_now(void) { return PS3_FT_ON() || t_spin_meter || rfom_waitstat_on() ? ps3_ft_now() : 0ull; }
extern "C" void rfom_ftw_span(unsigned tag, unsigned long long t0, ppu_context* ctx)
{
    if (!t0) return;
    const unsigned long long t1 = ps3_ft_now();
    if (t1 > t0) rfom_waitstat_span(tag, (uint32_t)ctx->lr, t1 - t0);
    if (t_spin_meter && t1 > t0)
        for (unsigned i = 0; i < sizeof s_jw_tag / sizeof s_jw_tag[0]; i++)
            if (s_jw_tag[i] == tag) { s_jw_ms[i] += (t1 - t0) / 1e6; break; }
    if (!PS3_FT_ON()) return;
    ps3_ft_span(PS3_FT_SYSCALL, (uint32_t)ctx->thread_id, 0x20000u | (tag & 0xFFFFu), tag, t0, t1);
}
/* func_001C9088 hooks (tools/hooks/game.json): begin at entry, work(1)/work(0)
 * around each func_001C8440 call, end at the return. */
static thread_local unsigned long long t_pw_t0 = 0, t_pw_x0 = 0;
static thread_local double t_pw_work = 0;
extern "C" void rfom_physwait_begin(void)
{
    if (!t_spin_meter) return;
    t_pw_t0 = ps3_ft_now(); t_pw_work = 0;
}
extern "C" void rfom_physwait_work(int start)
{
    if (!t_spin_meter || !t_pw_t0) return;
    const unsigned long long t = ps3_ft_now();
    if (start) t_pw_x0 = t;
    else if (t_pw_x0) { t_pw_work += (double)(t - t_pw_x0); t_pw_x0 = 0; }
}
extern "C" void rfom_physwait_end(void)
{
    if (!t_spin_meter || !t_pw_t0) return;
    const double w = (double)(ps3_ft_now() - t_pw_t0) - t_pw_work;
    if (w > 0) s_phys_wait_ms += w / 1e6;
    t_pw_t0 = t_pw_x0 = 0;
}

/* Resistance port: func_001C821C starts an SPU job list and polls it for
 * completion with no timeout -- every recent York freeze sits there with the
 * SPUs idle. rfom_jobwait_begin() marks the start of a wait; each poll that
 * reports "not done" calls rfom_jobwait_spin(obj). After 3 s it dumps the job
 * list (header, per-SPU counters, entries) once; with JOBWAIT_ABANDON=<sec> it
 * reports the list done after that long (default 0 = keep waiting). */
static thread_local unsigned long long s_jw_t0 = 0;
static thread_local int s_jw_dumped = 0;
extern "C" void rfom_jobwait_begin(void) { s_jw_t0 = GetTickCount64(); s_jw_dumped = 0; }
extern "C" int rfom_jobwait_spin(uint32_t obj)
{
    const unsigned long long now = GetTickCount64();
    if (!s_jw_t0) s_jw_t0 = now;
    const unsigned long long waited = now - s_jw_t0;
    if (waited >= 3000 && !s_jw_dumped) {
        s_jw_dumped = 1;
        const uint32_t list = vm_read32(obj + 4);
        fprintf(stderr, "[jobwait] 001C821C stuck %llums: obj=0x%08X list=0x%08X\n", waited, obj, list);
        fprintf(stderr, "[jobwait] obj :");
        for (int i = 0; i < 8; i++) fprintf(stderr, " %08X", vm_read32(obj + i * 4));
        fprintf(stderr, "\n[jobwait] list:");
        for (int i = 0; i < 16; i++) fprintf(stderr, " %08X", vm_read32(list + i * 4));
        const uint32_t idx = vm_read16(list + 0x10), cnt = vm_read16(list + 0x12);
        fprintf(stderr, "\n[jobwait] next=%u lim=%u per-SPU:", idx, cnt);
        for (int i = 0; i < 6; i++) fprintf(stderr, " %u", vm_read16(list + 0x14 + i * 2));
        fprintf(stderr, "\n[jobwait] entries:");
        for (int i = 0; i < 24; i++) {
            if (i % 6 == 0) fprintf(stderr, "\n   [%2d]", i);
            fprintf(stderr, " %08X%08X", vm_read32(list + 0x20 + i * 8), vm_read32(list + 0x24 + i * 8));
        }
        fprintf(stderr, "\n");
        /* The SPURS instance the job manager runs under (obj word 0): the
         * kernel's per-workload ready counts, state, enabled/signal bits. */
        const uint32_t sp = vm_read32(obj);
        fprintf(stderr, "[jobwait] spurs 0x%08X:", sp);
        for (int i = 0; i < 0xC0; i += 4) {
            if (i % 32 == 0) fprintf(stderr, "\n   +%03X", i);
            fprintf(stderr, " %08X", vm_read32(sp + i));
        }
        fprintf(stderr, "\n");
        fflush(stderr);
    }
    static int ab = -1;
    if (ab < 0) { const char* e = getenv("JOBWAIT_ABANDON"); ab = e ? atoi(e) : 5; }
    if (ab > 0 && waited >= (unsigned long long)ab * 1000ull) {
        static long n = 0;
        if (++n <= 20) fprintf(stderr, "[jobwait] abandoning job list 0x%08X after %llums (%ld)\n", vm_read32(obj + 4), waited, n);
        s_jw_t0 = 0;
        return 1;
    }
    return 0;
}
/* Resistance port: func_000508A8 waits for an SPU job to set bit 0x2 of a
 * status word, warning once a second and never giving up. When the job is lost
 * the game froze there with every SPU idle. rfom_flagwait_begin() at entry;
 * rfom_flagwait_timeout() on each 1 s warning returns 1 after FLAGWAIT_ABANDON
 * seconds (default 3, 0 = wait forever) and the wait is treated as done. */
static thread_local int s_fw_n = 0;
extern "C" void rfom_flagwait_begin(void) { s_fw_n = 0; }
extern "C" int rfom_flagwait_timeout(const char* where)
{
    static int lim = -1;
    if (lim < 0) { const char* e = getenv("FLAGWAIT_ABANDON"); lim = e ? atoi(e) : 3; }
    ++s_fw_n;
    if (!lim || s_fw_n < lim) return 0;
    static long n = 0;
    if (++n <= 20 || (n % 100) == 0)
        fprintf(stderr, "[flagwait] %s: SPU flag never set after %d s -- carrying on (%ld so far)\n", where, s_fw_n, n);
    s_fw_n = 0;
    return 1;
}
/* Resistance port: func_00050DA8 is the game's spin delay -- 32 `or r31,r31,r31`
 * (Cell's "lower my priority" no-op) called on every turn of its SPU-flag wait
 * loops (func_000513C0 and its neighbours). Lifted, it is an empty function: the
 * main thread re-reads the flag word as fast as it can, competing with its
 * hyper-thread sibling and pulling the cache line away from the SPU thread that
 * writes it. PORT_SPIN_RELAX=<n> runs n PAUSE instructions there instead
 * (default 4, a fraction of a microsecond); 0 = the old empty delay. */
#include <immintrin.h>
/* PORT_HITCH_LOG: time the main thread spends turning in these SPU-flag wait
 * loops. Lifted guest code, so the hitch split counts it as "game busy"; this
 * pulls the SPU-job wait back out of it. Consecutive turns less than 0.5 ms
 * apart are one wait. Set and read on the main thread only. */
static thread_local long long t_spin_last = 0;
extern "C" void rfom_spin_relax(void)
{
    static int n = -1;
    if (n < 0) { const char* e = getenv("PORT_SPIN_RELAX"); n = e && *e ? atoi(e) : 4; if (n < 0 || n > 64) n = 4; }
    for (int i = 0; i < n; i++) _mm_pause();
    if (t_spin_meter) {
        const long long now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const long long d = now - t_spin_last;
        if (d > 0 && d < 500000) s_spin_wait_ms += d / 1e6;
        t_spin_last = now;
    }
}
/* ---------------------------------------------------------------------------
 * Resistance port (v126): frame rate.
 *
 * The game clock (0x10330B40) clamps every frame's step to [min, max] (clock
 * +4 / +8, func_001EAA40). Gameplay sets both to 1/30, so the simulation
 * advances a fixed 1/30 s per frame. The frame limiter (func_001E5D0C) waits
 * until 0.9 x min has passed since the previous flip, then flips; on the PS3
 * the flip itself then waits in the RSX for label 68, which the game's vblank
 * handler raises every 2nd vblank, and that made it exactly 30 fps. That
 * acquire does not block here (GCM_SEMA_ACQUIRE=0), so the limiter alone set
 * the pace: 0.9 x 1/30 = 30 ms -- 33 fps with 1/30 steps, the game running
 * 10% fast.
 *
 * RFOM_FPS=<n> (default 60): min step = 1/n and the limiter waits the full
 * step, precisely (host wait, not 500 us spins). The game's max stays (1/30 in
 * gameplay), so the step is the real frame time anywhere between n and 30 fps
 * and the game runs at real speed. RFOM_FPS=30 is the original 30 fps without
 * the 10% overspeed. RFOM_FPS=0 = uncapped (240). RFOM_FPS=orig = untouched.
 * RFOM_DT_MAX=<s> raises the max step (e.g. 0.05: real speed down to 20 fps;
 * the game itself slows down below 30 fps otherwise, as on the PS3).
 * Above 60 the PPU-side cellGcmSetWaitFlip would hold every frame for the
 * 60 Hz flip beat, so it stops blocking there.
 * RFOM_WAITFLIP_FREE (default 1; 0 = off): it stops blocking at any frame cap,
 * 60 included. On the PS3 SetWaitFlip makes the RSX wait for the flip, not
 * the PPU; blocking the PPU here made it wait for the RSX to finish and flip
 * the previous frame before it could start the next (frame = PPU + RSX
 * instead of the larger of the two), and fixed-refresh pacing stepped down
 * 72 -> 60 -> 51 -> 45 fps on a PC that the block engaged on at 60 (gh #41).
 * The frame limiter paces the game instead, as above 60. RFOM_FPS=orig (the
 * game paces itself) keeps the wait.
 * -----------------------------------------------------------------------*/
extern "C" uint64_t ppu_timebase_now(void);
extern "C" void ppu_gcm_pump(void);
extern "C" void cellGcm_set_waitflip_block(int on);
extern "C" void* g_kbm_hwnd;           /* cellPad.c: the game window */
static volatile int s_rf_mode = -2;    /* -2 unset, -1 original, else the fps target */
static float s_rf_min = 1.0f / 60.0f;  /* min step (s) */
static double s_rf_fps = 60.0;         /* the RFOM_FPS target (fractional), -1 original */
static volatile double s_rf_pace = 0.0; /* fixed-refresh pacing's limit (rfom_fps_pacing_set), 0 = none */
static float s_rf_max = 0.0f;          /* max step floor (s), 0 = the game's own */
static int rfom_waitflip_free(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_WAITFLIP_FREE"); on = !(e && e[0] == '0'); }
    return on;
}
static void rfom_fps_init(void)
{
    if (s_rf_mode != -2) return;
    int m = 60;
    double fm = 0.0;   /* fractional RFOM_FPS (e.g. 82.5) */
    const char* e = getenv("RFOM_FPS");
    if (e && *e) {
        if (!_stricmp(e, "orig") || !_stricmp(e, "original") || !_stricmp(e, "off")) m = -1;
        else if (!_stricmp(e, "vrr")) {
            /* VRR (G-Sync / FreeSync): just under the game monitor's refresh rate, so every
             * frame stays inside the VRR range: hz - hz^2/3600 (144 -> 138, 165 -> 157). */
            int hz = 0;
            MONITORINFOEXW mi; mi.cbSize = sizeof mi;
            DEVMODEW dm; memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm;
            HMONITOR mon = g_kbm_hwnd ? MonitorFromWindow((HWND)g_kbm_hwnd, MONITOR_DEFAULTTOPRIMARY) : NULL;
            if (mon && GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) hz = (int)dm.dmDisplayFrequency;
            else if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) hz = (int)dm.dmDisplayFrequency;
            if (hz < 30) hz = 60;
            m = (int)(hz - (double)hz * hz / 3600.0);
            if (m < 30) m = 30;
            fprintf(stderr, "[fps] RFOM_FPS=vrr: %d Hz monitor -> %d fps cap\n", hz, m);
        }
        else { fm = strtod(e, nullptr); if (!(fm > 0.0)) fm = 240.0; if (fm < 30.0) fm = 30.0; if (fm > 1000.0) fm = 1000.0; m = (int)(fm + 0.5); }
    }
    if (m > 0 && m < 30) m = 30;
    if (m > 1000) m = 1000;
    const char* x = getenv("RFOM_DT_MAX");
    float mx = x ? (float)atof(x) : 0.0f;
    if (mx < 0.0f) mx = 0.0f;
    if (mx > 0.1f) mx = 0.1f;
    if (!(fm > 0.0) || (int)(fm + 0.5) != m) fm = (double)m;
    s_rf_fps = m > 0 ? fm : -1.0;
    s_rf_min = m > 0 ? (float)(1.0 / fm) : 0.0f;
    s_rf_max = mx;
    if (m > 60 || (m > 0 && rfom_waitflip_free())) cellGcm_set_waitflip_block(0);
    s_rf_mode = m;
    if (m < 0) fprintf(stderr, "[fps] RFOM_FPS=orig: the game's own pacing (33 fps, 1/30 steps)\n");
    else fprintf(stderr, "[fps] target %.4g fps: min step %.5f s, max step %s%s\n", fm, (double)s_rf_min,
                 mx > 0.0f ? "raised to " : "the game's", mx > 0.0f ? x : "");
    /* Default stays 60. R2/R3 show stick / jump-to-move faults above ~75 fps
     * (fixed-step code fed variable steps); R1 has had frame-count-timed code
     * misbehave at high rates too (v170 scripted walks, v174 menu dimming). */
    if (m > 75) {
        fprintf(stderr, "[fps] WARNING: frame cap %d fps is above 75 -- the game simulates in steps designed for 30 fps; "
                        "movement, scripted sequences or menus may misbehave. RFOM_FPS=60 is the tested default.\n", m);
    }
}
/* RFOM_DISPLAY_SYNC fixed-refresh pacing (rsx_d3d12_backend.c pacing_apply, render thread): the frame
 * limit becomes refresh / k (/ the frame-generation multiplier), e.g. 55 or 41.25 at 165 Hz; 0 = back
 * to RFOM_FPS. Not with RFOM_FPS=orig. Above 60 SetWaitFlip stops blocking, as for RFOM_FPS > 60. */
extern "C" double rfom_pacing_correction_ms(void);   /* rsx_d3d12_backend.c (0 without the renderer) */
extern "C" double rfom_pacing_correction_ms_default(void) { return 0.0; }
#pragma comment(linker, "/alternatename:rfom_pacing_correction_ms=rfom_pacing_correction_ms_default")
extern "C" double rfom_fps_target(void)
{
    rfom_fps_init();
    return s_rf_mode < 0 ? -1.0 : s_rf_fps;
}
/* rfom_reflex.cpp: the frame cap in effect now (fps, -1 = RFOM_FPS=orig); *pacing = set by fixed-refresh pacing */
extern "C" double rfom_fps_limit_now(int* pacing)
{
    rfom_fps_init();
    const double p = s_rf_pace;
    if (pacing) *pacing = s_rf_mode >= 0 && p > 0.0;
    return s_rf_mode < 0 ? -1.0 : p > 0.0 ? p : s_rf_fps;
}
extern "C" void rfom_fps_pacing_set(double fps)
{
    rfom_fps_init();
    if (s_rf_mode < 0) return;
    if (fps > 1000.0) fps = 1000.0;
    if (fps > 0.0 && fps < 20.0) fps = 20.0;
    const double was = s_rf_pace > 0.0 ? s_rf_pace : s_rf_fps;
    const double eff = fps > 0.0 ? fps : s_rf_fps;
    s_rf_pace = fps > 0.0 ? fps : 0.0;
    if (eff == was) return;
    s_rf_min = (float)(1.0 / eff);
    if (!(s_rf_mode > 0 && rfom_waitflip_free()) && (eff > 60.5) != (was > 60.5)) cellGcm_set_waitflip_block(eff > 60.5 ? 0 : 1);
    fprintf(stderr, "[fps] frame limit %.4g fps (%s)\n", eff, fps > 0.0 ? "fixed-refresh pacing" : "RFOM_FPS again");
}
/* v170: scripted player sequences (a chapter's opening walk: input locked,
 * the game walks and turns the player) are timed in frames, and at high frame
 * rates they ended after a fraction of the walk. While one runs (player byte
 * +0x3F07 == 1, set by rfom_mouselook_pre) the game keeps its own 1/30 step,
 * i.e. the original 30 fps; full rate returns with control. RFOM_SCRIPT30=0 off. */
static volatile int g_rfom_scripted;
static int rfom_script30_on(void)
{
    static int en = -1; if (en < 0) { const char* e = getenv("RFOM_SCRIPT30"); en = e ? atoi(e) : 1; }
    return en;
}
/* The look hook sets g_rfom_scripted only after the player update has already
 * played recording frame 0 (func_002AC0CC: replay copy 0x291F9C, then look
 * vtable +0x20), so that frame's clock tick missed the pin. The pin itself is
 * already there: player spawn func_002AC784 @0x2AD108 sets clock min = max
 * (1/30, or 0.04) and the recording manager *0x1034F804 has frames left
 * (+0xD4 < +0xD8, base +0xC0); func_002AC0CC @0x2AC650 restores the clock in
 * the update that plays the last frame. */
static int rfom_replay_pinned(uint32_t bits)
{
    if (!rfom_script30_on()) return 0;
    if (vm_read32(0x10330B44u) != bits || vm_read32(0x10330B48u) != bits) return 0;
    const uint32_t r = vm_read32(0x1034F804u);
    if (!r || r >= 0xF0000000u || !vm_read32(r + 0xC0)) return 0;
    return (int32_t)vm_read32(r + 0xD4) < (int32_t)vm_read32(r + 0xD8);
}
/* rsx_d3d12_backend.c pacing_apply: the fixed-refresh step-down ignores these 30 fps frames */
extern "C" int rfom_pacing_hold(void) { return g_rfom_scripted; }
extern "C" volatile unsigned long long g_rfom_play_ms;
/* RFOM_LIMITER_DEADLINE (default 1; 0 = the old wait, "period after the previous flip"): the limiter
 * waits for a fixed deadline grid (rfom_limiter_deadline.h), so a 60 cap averages 60.00 fps instead of
 * ~59.0-59.8 (the old wait lost the flip call and the wake-up overshoot every frame). Its catch-up frames
 * are at least RFOM_DL_FLOOR x the period long, and the min step below is lowered to that floor (both
 * hook sites read it: the limiter's period, func_001E5D0C, and the game clock, func_001EAA40), so the
 * clock steps every frame by its real time -- game time = real time, as before. The limiter undoes the
 * scaling for its period (t_rf_dl_scaled: rfom_dt_min runs right before rfom_frame_wait on that thread).
 * Scripted 30 fps / replay pins keep the game's fixed step and the old wait; with Reflex's limit or
 * fixed-refresh pacing on, neither the min step nor the wait changes (rfom_dl_use: bit-identical to
 * RFOM_LIMITER_DEADLINE=0). If one of those switches on between the limiter's rfom_dt_min call and its
 * wait, that one frame's period is still un-scaled exactly (the flag) and takes the old wait. */
#include "rfom_limiter_deadline.h"
static int rfom_dl_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_LIMITER_DEADLINE"); on = !(e && e[0] == '0'); }
    return on;
}
extern "C" unsigned rfom_reflex_limit_us(void);   /* rfom_reflex.cpp: Reflex's frame limit (us), 0 = none */
static thread_local int t_rf_dl_scaled;
static double rfom_dl_scale(double v)
{
#ifdef R1_NATIVE_CE_HOST
    const int use = rfom_dl_use(rfom_dl_on(), s_rf_pace, 0);
#else
    const int use = rfom_dl_use(rfom_dl_on(), s_rf_pace, rfom_reflex_limit_us());
#endif
    if (use) t_rf_dl_scaled = 1;
    return rfom_dl_min_step(v, use);
}
static volatile unsigned long long s_rf_upd_ms;
extern "C" void rfom_player_tick(void) { s_rf_upd_ms = GetTickCount64(); }
#include "rfom_freecam.inc"   /* RFOM_FREECAM: photo mode free camera (clock frozen below) */
extern "C" double rfom_dt_min(uint32_t bits)
{
    rfom_fps_init();
    t_rf_dl_scaled = 0;
    if (g_rfom_freecam) return 0.0001;
    float v; memcpy(&v, &bits, 4);
    if (s_rf_mode < 0 || !(v > 0.0f)) return (double)v;
    if (g_rfom_scripted || rfom_replay_pinned(bits)) return (double)v;
    /* v174: menus over the game (pause, options) at 60 fps. At 165 the pause
     * menu's full-screen dimming layer was left out of some frames (the game's
     * menu code skips it now and then at high rates): a visible flicker every
     * few seconds. The look code not running for 200 ms = a menu is up. */
    /* RFOM_MENU_FPS=<n> (default 90; 0 = off). #55: "a menu is up" = the player update itself
     * (func_002A4D14, rfom_player_tick) has not run for 200 ms. The look code alone also stops while
     * driving, scoped or in some animations, which left the menu rate on in play. */
    { static int en = -1; if (en < 0) { const char* e = getenv("RFOM_MENU_FPS"); en = e ? atoi(e) : 90; }
      const unsigned long long u = s_rf_upd_ms;
      const int menu = en > 0 && u && GetTickCount64() - u > 200;
      static int was = 0;
      if (menu != was) { was = menu; static int n = 0;
          if (n++ < 40) fprintf(stderr, "[menufps] %s\n", menu ? "menu up: menu frame rate" : "play: full frame rate"); }
      if (menu) {
          const float m = 1.0f / (float)en; return rfom_dl_scale((double)(s_rf_min > m ? s_rf_min : (m < v ? m : v))); } }
    return rfom_dl_scale((double)(s_rf_min < v ? s_rf_min : v));
}
/* RFOM_AI_RATE30 (default 1; 0 = the game's frame count): the AI round-robin
 * (frame % P == phase in 13 game.elf AI functions, hooks in tools/hooks/game.json)
 * counts 30 Hz ticks of the game clock, so each agent thinks every 16/30 s as
 * on the PS3, not twice as often at 60 fps. Logic: rfom_ai_rate.h. */
#include "rfom_ai_rate.h"
extern "C" uint64_t rfom_ai_rr(uint32_t frame, uint32_t p, uint64_t orig)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_AI_RATE30"); en = !(e && e[0] == '0'); }
    if (!en || frame != vm_read32(0x10330BD0u)) return orig;
    static SRWLOCK lk = SRWLOCK_INIT;
    static rfom_ai_rr_state st;
    const uint64_t ticks = ((uint64_t)vm_read32(0x10330BA8u) << 32) | vm_read32(0x10330BACu);
    AcquireSRWLockExclusive(&lk);
    const uint64_t r = rfom_ai_rr_eval(&st, frame, ticks, p, orig);
    ReleaseSRWLockExclusive(&lk);
    return r;
}
extern "C" double rfom_dt_max(uint32_t bits)
{
    rfom_fps_init();
    if (g_rfom_freecam) return 0.0001;
    float v; memcpy(&v, &bits, 4);
    if (s_rf_mode < 0 || !(v > 0.0f)) return (double)v;
    return (double)(s_rf_max > v ? s_rf_max : v);
}
extern "C" double rfom_limit_factor(double f)
{
    rfom_fps_init();
    return s_rf_mode < 0 ? f : 1.0;
}
/* The limiter's wait: until `target` timebase ticks have passed since the
 * previous flip's stamp (u64 at last_ea). 0 = run the game's own loop. */
extern "C" void rfpf_frame_tick(void);   /* rfom_pcfeat.cpp: F3 overlay frame times */
extern "C" void rfx_frame_tick(void);    /* rfom_pcextra.cpp: benchmark frame times */
extern "C" void rfom_reflex_sim_end(void);     /* rfom_reflex.cpp: NVIDIA Reflex markers + sleep */
extern "C" void rfom_reflex_sim_start(void);
extern "C" unsigned rfom_reflex_limit_us(void);   /* rfom_reflex.cpp: Reflex's frame limit (us), 0 = none */
static int rfom_frame_wait_impl(uint64_t target, uint32_t last_ea);
/* rsx_d3d12_backend.c pacing_apply: 1 while the port's frame limiter runs (the game exe's frame-wait hook,
 * last 1 s). The front end (ResistanceFoM.exe: title screen, main menu) has no such hook and paces itself,
 * so a refresh / k plan there is only a vsync interval it can't keep (issue #43). */
static volatile unsigned long long s_rf_wait_ms;
extern "C" int rfom_pacing_limiter_live(void)
{
    const unsigned long long t = s_rf_wait_ms;
    return t && GetTickCount64() - t < 1000;
}
/* PORT_STATS_LOG=1: periodic statistics lines in run.log (off by default). Also used by the game hooks. */
extern "C" int rfom_stats_log(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PORT_STATS_LOG"); const char* d = getenv("PORT_DIAG");
                  on = (e && atoi(e)) || (d && atoi(d)) ? 1 : 0; }   /* PORT_DIAG=1 includes the statistics */
    return on;
}
#include "port_hitchcatch.h"   /* PORT_HITCHCATCH=<ms>: stacks of the key threads on a hitch */
#include "port_ppu_sample.h"   /* PORT_PPU_SAMPLE=1: main PPU thread sampling profiler */
/* PORT_HITCH_LOG=1 (off by default; Launcher: Advanced > Testing): where the
 * level program's frame time goes, the Fall of Man counterpart of the R2/R3
 * "[hitch] 5 s:" line. Every 5 s: frame-time p50 / p99 / max, frames over 25
 * and 50 ms and of 1 s or more, and the average frame split into game busy
 * (PPU code), blocked in firmware imports / lv2 syscalls (SPU jobs, sync, the
 * RSX), and the frame limiter / Reflex wait -- plus raw SPU restarts and slow
 * present blits in the window. Each frame of PORT_HITCH_MS (default 50) or
 * more also gets a "[hitch] frame" line (10 per window at most) with its own
 * split and top waits, and the seconds since the first frame so a frametimes
 * stall can be found in run.log. Frames that span a focus / PC-menu pause are
 * left out. */
extern "C" double rfom_mw_take(char* buf, int cap, int k, double frames);
extern "C" double rfom_mw_total(void);
extern "C" void rfom_mw_set_main_thread(void);
extern "C" void rfx_level_name(char* buf, int cap);   /* rfom_pcextra.cpp */
extern "C" long rfx_movie_state(int* playing);        /* rfom_pcextra.cpp */
extern "C" int rfom_mw_take_longest(char* buf, int cap, double min_ms);   /* ppu_hle.cpp */
extern "C" void rfom_mw_win_enable(void);                                /* ppu_hle.cpp: PORT_HITCH_IMPORTS */
extern "C" void rfom_mw_win_take(char* buf, int cap, int k, double frames);
extern "C" void rfom_mw_win_frame(int counted);
extern "C" int ppu_fs_take_slow_read(char* buf, int cap, double min_ms);  /* ppu_fs.cpp */
extern "C" volatile long g_spu_raw_starts;            /* spu_raw.c */
#ifdef R1_NATIVE_CE_HOST
static constexpr long g_rsx_blit_slow = 0; // No legacy blit worker.
#else
extern "C" volatile long g_rsx_blit_slow;             /* rsx_d3d12_backend.c */
#endif
extern "C" volatile int g_ps3_host_paused;            /* sys_ppu_thread.c */
extern "C" volatile long g_ps3_host_pause_gen;
static int s_ct_on = -1;   /* RFOM_GPU_TIMING [cputime] owns rfom_mw_take when on */
static int hitch_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PORT_HITCH_LOG"); on = (e && atoi(e) > 0) ? 1 : 0; }
    return on;
}
static double hitch_now_ms(void)
{
    return (double)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count() / 1000.0;
}
static void hitch_frame(double t_end, double wait_ms)
{
    static double prev = 0, t_first = 0, t_win = 0, hitch_ms = 50.0, mw_prev = 0;
    static float iv[8192]; static unsigned n = 0, o25 = 0, o50 = 0, o1s = 0, paused = 0, lines = 0;
    static double s_busy = 0, s_blk = 0, s_wait = 0, s_sum = 0, s_spin = 0, spin_prev = 0;
    static double s_phys = 0, phys_prev = 0, jw_prev[sizeof s_jw_tag / sizeof s_jw_tag[0]] = {}, s_jw[sizeof s_jw_tag / sizeof s_jw_tag[0]] = {};
    static long pgen = 0, spu0 = 0, blit0 = 0, spu_f = 0, blit_f = 0, mgen = 0;
    static unsigned movies = 0;
    static int imp = -1;   /* PORT_HITCH_IMPORTS=1: the window's top imports on the 5 s line */
    if (!t_first) {
        t_first = t_win = prev = t_end;
        rfom_mw_set_main_thread();
        t_spin_meter = 1;
        mgen = rfx_movie_state(nullptr);
        const char* e = getenv("PORT_HITCH_MS"); if (e && atof(e) >= 5.0) hitch_ms = atof(e);
        pgen = g_ps3_host_pause_gen; spu0 = spu_f = g_spu_raw_starts; blit0 = blit_f = g_rsx_blit_slow;
        mw_prev = rfom_mw_total();
        { const char* ei = getenv("PORT_HITCH_IMPORTS"); imp = (ei && atoi(ei) > 0) ? 1 : 0; }
        if (imp) { rfom_mw_win_enable(); rfom_mw_win_frame(0); }
        fprintf(stderr, "[hitch] on (PORT_HITCH_LOG=1): 5 s breakdown + frames of %.0f ms or more%c", hitch_ms, 10);
        return;
    }
    const double d = t_end - prev; prev = t_end;
    const double mw = rfom_mw_total(); double blk = mw - mw_prev; mw_prev = mw;
    char top[256]; top[0] = 0;
    const int own_mw = s_ct_on <= 0;
    const int is_hitch = d >= hitch_ms;
    if (own_mw) rfom_mw_take(top, (int)sizeof top, is_hitch ? 3 : 0, 1.0);   /* per-frame top waits */
    char lng[160], frd[260];   /* the frame's longest single call and slowest cellFsRead (reset every frame) */
    const int has_lng = rfom_mw_take_longest(lng, (int)sizeof lng, is_hitch ? 20.0 : 1e30);
    const int has_frd = ppu_fs_take_slow_read(frd, (int)sizeof frd, is_hitch ? 10.0 : 1e30);
    double spin = s_spin_wait_ms - spin_prev; spin_prev = s_spin_wait_ms;
    double phys = s_phys_wait_ms - phys_prev; phys_prev = s_phys_wait_ms;
    double jw[sizeof s_jw_tag / sizeof s_jw_tag[0]];
    for (unsigned i = 0; i < sizeof jw / sizeof jw[0]; i++) { jw[i] = s_jw_ms[i] - jw_prev[i]; jw_prev[i] = s_jw_ms[i]; }
    int mplay = 0; const long mg = rfx_movie_state(&mplay);
    const int movie = mg != mgen || mplay; mgen = mg;   /* a cutscene movie was opened or played in this frame */
    const long g = g_ps3_host_pause_gen;
    const long spu = g_spu_raw_starts, blit = g_rsx_blit_slow;
    if (imp > 0) rfom_mw_win_frame(!(g != pgen || g_ps3_host_paused) && !movie);   /* only the frames n counts */
    if (g != pgen || g_ps3_host_paused) { pgen = g; paused++; spu_f = spu; blit_f = blit; }
    else if (movie) {
        movies++;
        if (is_hitch && lines < 10) {
            lines++;
            char lv[32]; rfx_level_name(lv, (int)sizeof lv);
            fprintf(stderr, "[hitch] frame %.1f ms at %.1f s%s%s%s: cutscene movie played in this frame (not counted as a stall)"
                            " | blocked in imports/syscalls %.1f%s%s%s%s%s%c",
                    d, (t_end - t_first) / 1000.0, lv[0] ? " (" : "", lv, lv[0] ? ")" : "",
                    blk > d ? d : blk, top[0] ? " (" : "", top, top[0] ? ")" : "", has_lng ? " | " : "", has_lng ? lng : "", 10);
        }
        spu_f = spu; blit_f = blit;
    }
    else {
        if (blk > d) blk = d;
        double w = wait_ms; if (w > d - blk) w = d - blk; if (w < 0) w = 0;
        const double busy = d - blk - w;
        if (spin > busy) spin = busy;
        if (phys > busy) phys = busy;
        s_spin += spin; s_phys += phys;
        for (unsigned i = 0; i < sizeof jw / sizeof jw[0]; i++) s_jw[i] += jw[i] > busy ? busy : jw[i];
        if (n < sizeof iv / sizeof iv[0]) iv[n] = (float)d;
        n++; s_sum += d; s_busy += busy; s_blk += blk; s_wait += w;
        if (d > 25.0) o25++;
        if (d > 50.0) o50++;
        if (d >= 1000.0) o1s++;
        if (is_hitch && lines < 10) {
            lines++;
            char lv[32]; rfx_level_name(lv, (int)sizeof lv);
            char sp[128] = "";
            if (spin >= 0.05 || phys >= 0.05)
                snprintf(sp, sizeof sp, " (of it %.1f waiting for SPU jobs, %.1f for the physics job list)", spin, phys);
            fprintf(stderr, "[hitch] frame %.1f ms at %.1f s%s%s%s: game busy %.1f%s, blocked in imports/syscalls %.1f%s%s%s, limiter wait %.1f ms%s%s%s%s%s%s%c",
                    d, (t_end - t_first) / 1000.0, lv[0] ? " (" : "", lv, lv[0] ? ")" : "",
                    busy, sp, blk, top[0] ? " (" : "", top, top[0] ? ")" : "", w,
                    spu != spu_f ? " | raw SPU restarted" : "", blit != blit_f ? " | slow present blit" : "",
                    has_lng ? " | " : "", has_lng ? lng : "", has_frd ? " | " : "", has_frd ? frd : "", 10);
        }
        spu_f = spu; blit_f = blit;
    }
    if (t_end - t_win < 5000.0) return;
    char wtop[640]; wtop[0] = 0;
    if (imp > 0) rfom_mw_win_take(wtop, (int)sizeof wtop, 6, n ? (double)n : 1.0);
    char jws[200]; int jn = 0; jws[0] = 0;
    for (unsigned i = 0; i < sizeof s_jw / sizeof s_jw[0] && n; i++)
        if (s_jw[i] / n >= 0.005)
            jn += snprintf(jws + jn, sizeof jws - jn, "%sfunc_%08X %.2f", jn ? ", " : "", s_jw_tag[i], s_jw[i] / n);
    if (n) {
        const unsigned m = n < sizeof iv / sizeof iv[0] ? n : (unsigned)(sizeof iv / sizeof iv[0]);
        std::sort(iv, iv + m);
        const double p50 = iv[m / 2], p99 = iv[(m * 99u) / 100u < m ? (m * 99u) / 100u : m - 1], mx = iv[m - 1];
        char lv[32]; rfx_level_name(lv, (int)sizeof lv);
        fprintf(stderr, "[hitch] 5 s: %u frames%s%s%s, %.1f fps | frame p50 %.1f, p99 %.1f, max %.1f ms | over 25 ms: %u, over 50 ms: %u, 1 s+: %u"
                        " | per frame: game busy %.2f (of it waiting for SPU jobs %.2f, physics job list %.2f), blocked in imports/syscalls %.2f, limiter wait %.2f ms"
                        "%s%s | raw SPU restarts %ld, slow present blits %ld, paused frames left out %u, movie frames left out %u%s%s%s%c",
                n, lv[0] ? " (" : "", lv, lv[0] ? ")" : "", s_sum > 0 ? n * 1000.0 / s_sum : 0.0, p50, p99, mx, o25, o50, o1s,
                s_busy / n, s_spin / n, s_phys / n, s_blk / n, s_wait / n,
                jws[0] ? " | sync job waits ms/frame (whole spans, may include the spin above): " : "", jws,
                spu - spu0, blit - blit0, paused, movies,
                lines >= 10 ? " (more hitch frames not listed)" : "",
                wtop[0] ? " | imports ms/frame: " : "", wtop, 10);
    }
    t_win = t_end; n = o25 = o50 = o1s = paused = lines = movies = 0; s_busy = s_blk = s_wait = s_sum = s_spin = s_phys = 0;
    for (unsigned i = 0; i < sizeof s_jw / sizeof s_jw[0]; i++) s_jw[i] = 0;
    spu0 = spu; blit0 = blit;
}
/* NVIDIA Reflex (RFOM_REFLEX): SIMULATION_END on entry; after the limiter's
 * wait, NvAPI_D3D_Sleep and SIMULATION_START of the next frame. Without frame
 * generation Reflex never paces the game by itself -- its sleep follows this
 * limiter; with it, Reflex's frame limit is the cap (RFOM_REFLEX_LIMIT, rfom_reflex.cpp). */
extern "C" int rfom_frame_wait(uint64_t target, uint32_t last_ea)
{
    const double hw0 = hitch_on() ? hitch_now_ms() : 0.0;
#ifndef R1_NATIVE_CE_HOST
    rfom_reflex_sim_end();
#endif
    const int r = rfom_frame_wait_impl(target, last_ea);
    port_hitchcatch_frame(-1, 0);   /* frame numbers / pauses: hitchcatch counts and watches g_ps3_host_paused */
    port_ppu_sample_frame();        /* PORT_PPU_SAMPLE=1: samples this (the main PPU) thread */
#ifndef R1_NATIVE_CE_HOST
    rfom_reflex_sim_start();
#endif
    if (hw0 > 0.0) { const double t = hitch_now_ms(); hitch_frame(t, t - hw0); }
    return r;
}
/* RFOM_GPU_TIMING=1 (CPU half; the renderer prints "[gputime]"): every
 * RFOM_GPU_TIMING_SEC (default 5) s, "[cputime]" splits the game (main)
 * thread's frame into limiter idle, time blocked inside firmware imports and
 * lv2 syscalls (waiting on SPU jobs, sync objects, the RSX), and the rest
 * (PPU busy). ppu_hle.cpp keeps the per-import totals. */
static double s_ct_idle = 0;
static double ct_now_ms()
{
    return (double)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count() / 1000.0;
}
static void ct_frame(double idle_ms)
{
    static double t0 = 0, prev = 0, worst = 0, period = 5000.0; static unsigned n = 0;
    const double now = ct_now_ms();
    s_ct_idle += idle_ms;
    if (prev) { const double d = now - prev; n++; if (d > worst) worst = d; }
    prev = now;
    if (!t0) { t0 = now; const char* e = getenv("RFOM_GPU_TIMING_SEC");
               if (e && atof(e) >= 1.0) period = atof(e) * 1000.0; return; }
    if (now - t0 < period || !n) return;
    char top[512];
    const double fr = (now - t0) / n;
    const double wait = rfom_mw_take(top, (int)sizeof top, 5, (double)n) / n;
    const double idle = s_ct_idle / n;
    double busy = fr - idle - wait; if (busy < 0) busy = 0;
    fprintf(stderr, "[cputime] %u frames, frame %.2f ms avg (%.2f worst): main thread busy %.2f, "
            "blocked in imports/syscalls %.2f, limiter idle %.2f ms/frame; top waits ms/frame: %s\n",
            n, fr, worst, busy, wait, idle, top[0] ? top : "-");
    t0 = now; n = 0; worst = 0; s_ct_idle = 0;
}
static int rfom_frame_wait_impl(uint64_t target, uint32_t last_ea)
{
    s_rf_wait_ms = GetTickCount64();
    if (s_ct_on < 0) { const char* e = getenv("RFOM_GPU_TIMING"); s_ct_on = (e && atoi(e) > 0) ? 1 : 0;
                       if (s_ct_on) rfom_mw_set_main_thread(); }
    const double ct0 = s_ct_on ? ct_now_ms() : 0.0;
    struct CtEnd { int on; double t0; ~CtEnd() { if (on) ct_frame(ct_now_ms() - t0); } } ct_end{ s_ct_on, ct0 };
    rfpf_frame_tick();
    rfx_frame_tick();
    rfom_fps_init();
    const int dl = t_rf_dl_scaled; t_rf_dl_scaled = 0;
    if (s_rf_mode < 0) return 0;
    /* RFOM_LIMITER_DEADLINE: target came from the min step lowered to the floor; the period is target / floor */
    const uint64_t floor_t = target;
    target = rfom_dl_period(target, dl);
    int grid = dl;
    /* Reflex paces the frame cap itself (DLSS Frame Generation, RFOM_REFLEX_LIMIT): a wait for the cap
     * (not a longer one: scripted 30 fps, menus) ends 5% early so the Reflex sleep right after it sets the
     * pace instead of the two limiters fighting. Without the phase lock (the limit is off with it). */
#ifdef R1_NATIVE_CE_HOST
    const unsigned rlu = 0;
#else
    const unsigned rlu = rfom_reflex_limit_us();
#endif
    const double rlt = (double)rlu * 79.8;
    if (rlu && (double)target < rlt * 1.02) { grid = 0; if ((double)target > rlt * 0.95) target = (uint64_t)(rlt * 0.95); }
    else if (s_rf_pace > 0.0) {   /* fixed-refresh pacing's phase lock (rsx_d3d12_backend.c): presents mid-refresh */
        grid = 0;   /* its correction works on the stamp-relative wait */
        double c = rfom_pacing_correction_ms() * 79800.0;
        const double lim = (double)target * 0.25;
        if (c > lim) c = lim; else if (c < -lim) c = -lim;
        target = (uint64_t)((double)target + c);
    }
    const uint64_t last = vm_read64(last_ea);
    static rfom_dl_state dls;
    uint64_t end;
    if (grid) end = rfom_dl_wait_end(&dls, ppu_timebase_now(), last, target, floor_t);
    else { rfom_dl_reset(&dls); end = last + target; }
    for (;;) {
        const uint64_t now = ppu_timebase_now();
        if ((int64_t)(now - end) >= 0) break;
        const double rem_us = (double)(end - now) / 79.8;
        ppu_gcm_pump();                       /* the usleep loop pumped vblank/flip work */
#ifdef _WIN32
        /* RFOM_LIMITER_TIMER (default 1): sleep on a high-resolution waitable
         * timer to ~0.5 ms before the deadline, then spin the rest. The old
         * ladder (Sleep(ms-1) above 2.6 ms, SwitchToThread below) burned up
         * to ~2.6 ms of a core per frame and woke late when Sleep's 1 ms
         * granularity rounded up. 0 = the old ladder. */
        static int tmode = -1; static HANDLE tmr = NULL;
        if (tmode < 0) {
            const char* e = getenv("RFOM_LIMITER_TIMER");
            tmode = (e && e[0] == '0') ? 0 : 1;
            if (tmode) {
                tmr = CreateWaitableTimerExW(NULL, NULL, 0x00000002u /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                             TIMER_ALL_ACCESS);
                if (!tmr) tmode = 0;
            }
        }
        if (tmode && rem_us > 700.0) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((rem_us - 500.0) * 10.0);   /* 100 ns units, relative */
            if (SetWaitableTimer(tmr, &due, 0, NULL, NULL, FALSE)) { WaitForSingleObject(tmr, INFINITE); continue; }
        }
        if (rem_us > 2600.0) Sleep((DWORD)(rem_us / 1000.0) - 1u);
        else if (rem_us > 150.0) SwitchToThread();
        else YieldProcessor();
#endif
    }
    /* frame pacing stats, every 5 s: frames, mean and worst frame time (PORT_STATS_LOG=1) */
    if (rfom_stats_log()) { static uint64_t t0 = 0, prev = 0, worst = 0; static unsigned n = 0; static double sum = 0;
      const uint64_t now = ppu_timebase_now();
      if (prev) { const uint64_t d = now - prev; sum += (double)d; n++; if (d > worst) worst = d; }
      prev = now;
      if (!t0) t0 = now;
      if (now - t0 >= 5ull * 79800000ull && n) {
          fprintf(stderr, "[fps] 5 s: %u frames, %.1f fps, frame %.2f ms avg, %.2f ms worst (target %.4g)\n",
                  n, n * 79800000.0 / (double)(now - t0), sum / n / 79800.0, (double)worst / 79800.0, s_rf_pace > 0.0 ? s_rf_pace : s_rf_fps);
          t0 = now; n = 0; sum = 0; worst = 0;
      } }
    return 1;
}

/* Resistance port (v130): the movie player's "wait for my event" helper
 * (func_005E9474: event at +0x1C8, sys_cond_wait with no timeout). At the end
 * of York's l02_s019 movie the audio output component (AudioDisplayPS3) sees
 * its controller's "done" flag and parks there; the controller then takes the
 * play-next-item path, stops the components and joins AudioDisplay -- which
 * nothing ever signals: black screen, joined forever. A bounded wait returns
 * to the component's step loop, which sees the stop request and exits; while
 * nothing stops it, it simply waits again. RFOM_MOVIE_EVWAIT_MS=<ms> (default
 * 100), 0 = the original unbounded wait.
 * The front end has the same helper (EBOOT func_005E70A4, same four callers):
 * at the end of an attract movie the player joins AudioDisplay while it is
 * parked there, and the menu stalled until a later movie happened to signal
 * the event (~20 s, RecompLauncher report 128478). Same bound, same switch. */
/* Resistance port (v134): field of view. The camera setter func_000B674C
 * takes the horizontal FOV in degrees (82 = the game's gameplay view, ~65 =
 * carbine zoom, ~27 = sniper scope) and derives the projection, the vertical
 * FOV (from the aspect) and the culling frustum from it, so widening it here
 * widens everything consistently. RFOM_FOV=<degrees> sets the gameplay FOV;
 * the widening tapers off below 82 so zoomed views keep their zoom and the
 * zoom-in animation stays smooth. 0 / unset = the original. */
#include <cmath>
#include "rfom_aspect.h"
#include "rfom_split.h"   /* split-screen co-op detection (issue #25) */
static volatile double g_rfom_game_fov = 82.0;   /* last FOV the game set (degrees, before widening) */
extern "C" volatile double g_rfom_view_fov;   /* v190e: cellPad.c scope mode reads the player's FOV */
static volatile double s_rfom_fov_live = -1.0;   /* the PC menu's FOV (degrees); -1 = RFOM_FOV */
extern "C" void rfom_fov_set_live(double deg) { s_rfom_fov_live = deg > 0.0 ? deg : 82.0; }
/* RFOM_ASPECT (ultrawide / Hor+): the camera setter func_000B674C takes the
 * aspect in f4 and derives the vertical FOV and the frustum from the
 * horizontal one. A 16:9 camera (aspect 1.70..1.86) is given the target
 * aspect, and its horizontal FOV widened by the same ratio, so the vertical
 * FOV stays and the sides open up (narrower targets, e.g. 16:10, keep the
 * horizontal FOV and gain height). The game's own culling follows the frustum.
 * The guest frame stays 16:9 in pixels; the D3D12 present stretches it to the
 * target aspect (g_rsx_aspect_mul), the same for every 16:9 camera: aiming down
 * sights uses its own (plain 16:9) camera, and deciding per camera flipped the
 * picture to 16:9 (GitHub issue #2); it is widened like the gameplay one and
 * refreshes the stretch too (rfom_aspect.h). The stretch is shown while such a
 * camera was set within RFOM_ASPECT_HOLD ms (default 2000; 0 = no timeout) or the
 * guest frames still draw a 3D scene since (RFOM_ASPECT_SCENE_HOLD, default 500 ms:
 * the game keeps its gameplay camera without setting it each frame), so
 * loading screens, 2D briefing / stats screens and menus, which set no 3D camera,
 * go back to their 16:9 letterbox; it ends at once when the target aspect has been
 * 16:9 for RFOM_ASPECT_OFF_MS (default 1000), and pauses while a movie plays
 * (flip mode 2), so movies keep their 16:9 letterbox. Once it is off outside play
 * (issue #2 on 0.3.1: the menu screen kept flipping 21:9 / 16:9), it stays off
 * until the on-foot look code runs again (g_rfom_play_ms, < 250 ms) or a 3D scene
 * has been drawn steadily for RFOM_ASPECT_REARM_MS (default 1000; 0 = off, the
 * 0.3.1 behaviour, as is RFOM_MENU_ASPECT=0; rfom_aspect_gate), so screens without
 * player control settle one way and stay. The front end's main menu
 * (ResistanceFoM.exe) has no camera hook and is never stretched.
 *   RFOM_ASPECT=auto (default): the game window's aspect | off | 21:9 | 32:9 | 2.39 ...
 * The hook passes the aspect as a NEGATIVE argument to rfom_fov_adjust (the
 * only per-call port function the lifted code declares there): it returns the
 * new aspect negated and remembers the ratio for the FOV call that follows. */
extern "C" volatile float g_rsx_aspect_mul;                 /* rsx_d3d12_backend.c */
extern "C" volatile unsigned long long g_rsx_aspect_ms;
static double rfom_fov_adjust_base(double f);
/* RFOM_GUN_FOV: the first-person weapon is drawn with its own camera (game.elf FUN_00019e38: view +0x1480, 0x300
 * after the world camera +0x1180; FOV = the weapon table's value scaled by the zoom, 50 when not aiming), so
 * RFOM_FOV never changed the gun. rfom_fov_note flags that camera for the FOV call that follows; its FOV is then
 * scaled by tan(gun / 2) / tan(50 / 2), so aiming keeps its zoom. 50 / unset = the game's. The PC menu sets it live. */
static thread_local int tl_gun_cam = 0;
static volatile double s_rfom_gun_live = -1.0;
extern "C" void rfom_gunfov_set_live(double deg) { s_rfom_gun_live = deg > 0.0 ? deg : 50.0; }
static double rfom_gun_fov_adjust(double f)
{
    static double k = -1.0, k_for = -2.0;
    const double base = 50.0, d2r = 3.14159265358979323846 / 180.0;
    const double live = s_rfom_gun_live;
    if (live >= 0.0 && live != k_for) {
        k_for = live;
        k = (live >= 30.0 && live <= 120.0) ? tan(live * 0.5 * d2r) / tan(base * 0.5 * d2r) : 1.0;
        fprintf(stderr, "[fov] weapon FOV %.0f (PC menu)%c", live, 10);
    }
    if (k < 0.0) {
        const char* e = getenv("RFOM_GUN_FOV");
        const double u = e ? atof(e) : 0.0;
        if (u >= 30.0 && u <= 120.0 && fabs(u - base) > 0.01) {
            k = tan(u * 0.5 * d2r) / tan(base * 0.5 * d2r);
            fprintf(stderr, "[fov] weapon FOV %.0f (game default %.0f)%c", u, base, 10);
        } else k = 1.0;
    }
    if (k == 1.0 || !(f > 1.0 && f < 179.0)) return f;
    double r = 2.0 * atan(tan(f * 0.5 * d2r) * k) / d2r;
    if (r > 170.0) r = 170.0;
    return r;
}
static thread_local double tl_hp = 1.0;
static thread_local int tl_hp_lod = 0;
static thread_local double tl_hp_aspect = 0.0;   /* the 16:9 aspect a Hor+ camera stood for (LOD fix) */
#ifdef R1_CE_USER_PLAY
extern "C" float rsx_present_window_aspect(void);
#endif
static double rfom_target_aspect(void)
{
    static int mode = -1;          /* 0 off, 1 auto, 2 fixed */
    static double fixed = 0.0, cur = 0.0;
    static ULONGLONG at = 0;
    if (mode < 0) {
        const char* e = getenv("RFOM_ASPECT");
        mode = 1;
        if (e && *e) {
            double a = 0.0, b = 0.0;
            if (!_stricmp(e, "off") || !strcmp(e, "0")) mode = 0;
            else if (!_stricmp(e, "auto")) mode = 1;
            else if (sscanf(e, "%lf:%lf", &a, &b) == 2 && a > 0.0 && b > 0.0) { mode = 2; fixed = a / b; }
            else if ((a = atof(e)) > 0.0) { mode = 2; fixed = a; }
        }
        if (mode == 2 && (fixed < 1.2 || fixed > 4.0)) { fprintf(stderr, "[aspect] RFOM_ASPECT=%s out of range (1.2..4), off\n", e); mode = 0; }
        fprintf(stderr, "[aspect] RFOM_ASPECT: %s\n", mode == 0 ? "off (16:9)" : mode == 1 ? "auto (window aspect)" : e);
    }
    if (mode == 0) return 0.0;
    if (mode == 2) return fixed;
#ifdef R1_CE_USER_PLAY
    const double window = rsx_present_window_aspect();
    if (window > 0.0) return window < 1.2 ? 1.2 : window > 4.0 ? 4.0 : window;
#endif
    const ULONGLONG now = GetTickCount64();
    if (now - at > 500) {
        at = now;
        RECT rc;
        if (g_kbm_hwnd && GetClientRect((HWND)g_kbm_hwnd, &rc) && rc.right > 0 && rc.bottom > 0) {
            double a = (double)rc.right / (double)rc.bottom;
            if (a < 1.2) a = 1.2;
            if (a > 4.0) a = 4.0;
            if (fabs(a - cur) > 0.001) {
                cur = a;
                fprintf(stderr, "[aspect] window aspect %.3f (%ldx%ld)%s\n", a, rc.right, rc.bottom,
                        fabs(a / (16.0 / 9.0) - 1.0) > 0.01 ? ": Hor+ on 16:9 cameras" : "");
            }
        }
    }
    return cur;
}
extern "C" double rfom_fov_adjust(double f)
{
    if (f < 0.0) {                 /* aspect query from the camera setter hook (see above) */
        const double a = -f, t = rfom_target_aspect();
        tl_hp = 1.0; tl_hp_lod = 0;
        /* rfom_aspect.h: every 16:9 camera (gameplay, ADS, scopes) is widened alike, and the present
         * stretch follows the target aspect, not the camera asked about (ADS flipped it, issue #2).
         * It ends only once the target has been 16:9 for RFOM_ASPECT_OFF_MS (default 1000) and 3 calls. */
        static rfom_aspect_state st = { 0, 1.0f, 0, 0 };
        static int off_ms = -1;
        if (off_ms < 0) { const char* e = getenv("RFOM_ASPECT_OFF_MS"); off_ms = e ? atoi(e) : 1000; if (off_ms < 0) off_ms = 0; }
        static SRWLOCK lk = SRWLOCK_INIT;   /* camera setters run on more than one thread */
        AcquireSRWLockExclusive(&lk);
        const int was = st.on;
        double base = 0.0;
        const double w = rfom_aspect_note(&st, a, t, GetTickCount64(), (unsigned)off_ms, 3, &base);
        const int on = st.on; const float mul = st.mul;
        ReleaseSRWLockExclusive(&lk);
        if (w != 1.0) {
            tl_hp = w; tl_hp_lod = 1; tl_hp_aspect = base;
            g_rsx_aspect_mul = mul;
            g_rsx_aspect_ms = GetTickCount64();
            { static ULONGLONG t0 = 0; static unsigned n = 0; static int said = 0;   /* once: how often */
              if (said < 2) { if (!t0) t0 = g_rsx_aspect_ms; n++;
                  if (!said) { said = 1; fprintf(stderr, "[aspect] Hor+: 16:9 camera (aspect %.3f) -> %.3f, horizontal FOV tan x%.3f%c", a, t, w, 10); }
                  else if (g_rsx_aspect_ms - t0 >= 5000) { said = 2; fprintf(stderr, "[aspect] Hor+ camera set %.1f times/s%c", n * 1000.0 / (double)(g_rsx_aspect_ms - t0), 10); } } }
            return -t;
        }
        if (was && !on) {   /* the target is back at 16:9: the present stops stretching */
            g_rsx_aspect_ms = 0; g_rsx_aspect_mul = 1.0f;
            fprintf(stderr, "[aspect] Hor+ off (target aspect %.3f for %d ms)%c", t, off_ms, 10);
        }
        return f;
    }
    const double hp = tl_hp;
    tl_hp = 1.0;
    const int gun = tl_gun_cam;
    tl_gun_cam = 0;
    double r = gun ? rfom_gun_fov_adjust(f) : rfom_fov_adjust_base(f);
    if (hp > 1.0 && r > 1.0 && r < 179.0) {
        const double d2r = 3.14159265358979323846 / 180.0;
        r = 2.0 * atan(tan(r * 0.5 * d2r) * hp) / d2r;
        if (r > 170.0) r = 170.0;
    }
    return r;
}
static double rfom_fov_adjust_base(double f)
{
    static double k = -1.0, k_for = -2.0;
    const double base = 82.0, zoom = 65.0, d2r = 3.14159265358979323846 / 180.0;
    const double live = s_rfom_fov_live;
    if (live >= 0.0 && live != k_for) {              /* changed in the PC menu */
        k_for = live;
        k = (live >= 30.0 && live <= 160.0) ? tan(live * 0.5 * d2r) / tan(base * 0.5 * d2r) : 1.0;
        fprintf(stderr, "[fov] horizontal FOV %.0f (PC menu)%c", live, 10);
    }
    if (k < 0.0) {
        const char* e = getenv("RFOM_FOV");
        const double u = e ? atof(e) : 0.0;
        if (u >= 30.0 && u <= 160.0 && fabs(u - base) > 0.01) {
            k = tan(u * 0.5 * d2r) / tan(base * 0.5 * d2r);
            fprintf(stderr, "[fov] horizontal FOV %.0f (game default %.0f)%c", u, base, 10);
        } else k = 1.0;
    }
    if (k == 1.0 || !(f > 1.0 && f < 179.0)) return f;
    double t = (f - zoom) / (base - zoom);
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    const double kk = 1.0 + (k - 1.0) * t;
    double r = 2.0 * atan(tan(f * 0.5 * d2r) * kk) / d2r;
    if (r > 170.0) r = 170.0;
    return r;
}
/* v182: the zoom-scaled mouse used the LAST FOV any camera was given. York has
 * other cameras (narrow ones -- spotlight/shadow views, monitors) set after the
 * player's in some places, so looking that way cut the mouse speed as if
 * zoomed ("a whole direction slows the mouse down"). Only the player's view
 * camera counts now: the camera object that is given the plain gameplay FOV
 * (82) -- re-learned whenever one is. RFOM_FOV_ANYCAM=1 = old. */
static volatile uint32_t s_rfom_view_cam = 0;
extern "C" void rfom_fov_note(uint32_t cam, double f)
{
    if (!(f > 1.0 && f < 179.0)) return;
    static int any = -1; if (any < 0) any = getenv("RFOM_FOV_ANYCAM") ? 1 : 0;
    if (fabs(f - 82.0) < 0.01) s_rfom_view_cam = cam;
    tl_gun_cam = s_rfom_view_cam && cam == s_rfom_view_cam + 0x300;   /* RFOM_GUN_FOV: the weapon camera */
    if (rfom_stats_log()) { static uint32_t seen[32]; static int ns = 0; int k = 0;   /* diag: distinct cameras (PORT_STATS_LOG=1) */
      for (; k < ns; k++) if (seen[k] == cam) break;
      if (k == ns && ns < 32) { seen[ns++] = cam;
          FILE* fl = fopen("logs\\cameras.txt", ns == 1 ? "w" : "a");
          if (fl) { fprintf(fl, "camera 0x%08X first fov %.2f\n", cam, f); fclose(fl); } } }
    if (any || cam == s_rfom_view_cam || !s_rfom_view_cam) { g_rfom_game_fov = f; g_rfom_view_fov = f; }
}
/* The camera's +0x10 / +0x14 (horizontal / vertical FOV, radians) drive the
 * game's level-of-detail choice, not the projection: widened, distant models
 * looked smaller and switched to far LODs (York's hex windows turned into a
 * glowing blue proxy). After the setter runs, put them back to the values the
 * UNwidened FOV gives; the projection and frustum keep the wide view. */
/* The view camera's real near / far / vertical FOV (the projection actually
 * used, read back right after the setter func_000B674C wrote them: +0x0 near,
 * +0x4 far, +0x14 vertical FOV in radians) for the FSR upscaler / frame
 * generation, which otherwise ran on placeholder 0.1 / 1000 / 1.0. 0 = none yet. */
extern "C" volatile float g_rfom_cam_near, g_rfom_cam_far, g_rfom_cam_vfov;   /* rsx_d3d12_backend.c (rsx_fsr.inc) */
static void rfom_cam_capture(uint32_t cam)
{
    if (s_rfom_view_cam && cam != s_rfom_view_cam) return;
    const uint32_t nb = vm_read32(cam + 0x0), fb = vm_read32(cam + 0x4), vb = vm_read32(cam + 0x14);
    float n, fr, v; memcpy(&n, &nb, 4); memcpy(&fr, &fb, 4); memcpy(&v, &vb, 4);
    if (!(n > 1e-4f && fr > n * 1.01f && fr < 1e7f && v > 0.05f && v < 3.0f)) return;
    if (n != g_rfom_cam_near || fr != g_rfom_cam_far) {
        static int said = 0;
        if (said < 4) { said++; fprintf(stderr, "[camera] view camera near %.3f far %.1f vfov %.1f deg (FSR camera)%c",
                                        (double)n, (double)fr, (double)v * 57.29578, 10); }
    }
    g_rfom_cam_near = n; g_rfom_cam_far = fr; g_rfom_cam_vfov = v;
}
extern "C" void rfom_fov_lod_fix(uint32_t cam, double f, double aspect)
{
    if (cam) rfom_cam_capture(cam);   /* before +0x14 is put back to the unwidened value below */
    if (!cam || !(aspect > 0.1)) return;
    const int hp = tl_hp_lod; tl_hp_lod = 0;
    if (hp && tl_hp_aspect > 0.1) aspect = tl_hp_aspect;
    if (!hp && fabs(rfom_fov_adjust(f) - f) < 1e-9) return;   /* not widened */
    const double d2r = 3.14159265358979323846 / 180.0;
    const double t = tan(f * 0.5 * d2r);
    const float h = (float)(f * d2r), v = (float)(2.0 * atan(t / aspect));
    uint32_t hb, vb; memcpy(&hb, &h, 4); memcpy(&vb, &v, 4);
    vm_write32(cam + 0x10, hb);
    vm_write32(cam + 0x14, vb);
}
/* Resistance port (v139): the RANDOM STEREO SOUND. The game picks its SCREAM
 * speaker layout from a global (0x1009FF38: 2 in the ELF, set to the output's
 * channel count -- 6 here -- by the audio-out setup func_000D2FFC once
 * cellAudioInit succeeds). The sound-system setup func_000D37B0 reads it
 * through func_000D316C: 6 -> "5ch_60_120" (5.1), 8 -> 7.1, anything else ->
 * "2ch_90". The two run on different threads; when the sound setup won the
 * race it read the initial 2 and the whole session mixed in the 2ch layout
 * (only L/R, quieter, positions wrong). Return the configured layout either
 * way. RFOM_SPEAKERS=6 / 8 / 2 (= the game's stereo layout always); unset =
 * 8 on a 7.1 host output, 6 on 5.1 (GitHub R1 #39: cellAudio now plays every
 * channel discretely on a 5.1 / 7.1 device), 2 on a stereo output: the audio-out
 * setup takes the output's channel count (cellAudioOutGetSoundAvailability, which
 * reports 5.1 here even on stereo), so on stereo the 5.1 layout panned for 5
 * speakers while only L/R reached the port -- 4 dB quieter, centre / rear sounds
 * lost (RecompLauncher report 202386). A PS3 on a stereo TV uses the game's own
 * stereo layout. RFOM_SPEAKERS=6 = old on stereo. An explicit value also wins
 * over the audio-out setup's own value. */
extern "C" int cellAudio_host_channels(void);
static int s_spk = -1, s_spk_forced = 0;
static int rfom_speaker_layout(void)
{
    if (s_spk < 0) { const char* e = getenv("RFOM_SPEAKERS"); int sp = (e && *e) ? atoi(e) : 0;
                     s_spk_forced = sp == 2 || sp == 6 || sp == 8;
                     if (!s_spk_forced) { const int hc = cellAudio_host_channels(); sp = hc >= 8 ? 8 : hc >= 6 ? 6 : 2; }
                     fprintf(stderr, "[audio] game speaker layout %d ch%s%c", sp, s_spk_forced ? " (RFOM_SPEAKERS)" : "", 10);
                     s_spk = sp; }
    return s_spk;
}
extern "C" uint32_t rfom_speakers(uint32_t v)
{
    const int sp = rfom_speaker_layout(), forced = s_spk_forced;
    if (sp == 2) return 2;
    if (forced && v != (uint32_t)sp) return (uint32_t)sp;
    if (v == 2) {
        static int n = 0;
        if (n < 2) { n++; fprintf(stderr, "[audio] speaker layout read before the audio-out setup -- using %d channels%c", sp, 10); }
        return (uint32_t)sp;
    }
    return v;
}
/* Resistance port (v144, diagnostic): the sound-layout setup chain, so the
 * next launch that comes up with broken sound says which step differed.
 * logs\sndsetup.txt (PORT_AUDIO_LOG=1; appended, one block per launch): audio-out setup
 * (D2FFC), sound setup (D37B0), the speaker-count getter's raw value, the
 * SCREAM bus count (515E4C) and every speaker layout the game selects
 * (51E738, with its name). rfom_snd_mode adds the layout in use each time the
 * 10 s channel monitor runs. */
static uint32_t s_snd_slot = 0;
static void snd_layout_name(uint32_t elem, char* out, int n)
{
    out[0] = 0;
    if (!elem) return;
    const uint32_t s = vm_read32(elem) + 52;
    int k = 0;
    for (int i = 0; i < 6 && k < n - 1; i++) {
        const uint32_t w = vm_read32(s + 4 * i);
        for (int b = 3; b >= 0 && k < n - 1; b--) {
            const char c = (char)(w >> (8 * b));
            if (!c) { out[k] = 0; return; }
            out[k++] = (c >= 32 && c < 127) ? c : '?';
        }
    }
    out[k] = 0;
}
static void snd_log(const char* line)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PORT_AUDIO_LOG"); on = (e && atoi(e)) ? 1 : 0; }
    if (!on) return;
    FILE* f = fopen("logs/sndsetup.txt", "a");
    if (!f) return;
    fprintf(f, "pid=%lu t=%llu tid=%lu %s\n", (unsigned long)GetCurrentProcessId(),
            (unsigned long long)GetTickCount64(), (unsigned long)GetCurrentThreadId(), line);
    fclose(f);
}
/* Resistance port (v170): multiplayer SCERT peer-certificate acceptance.
 *
 * The online stack (Medius client 3.01.0001) authenticates the SERVER with an
 * SCERT certificate as its very first act on TCP :10071. We cannot obtain a
 * Sony-signed certificate for a community server, so the decision has to be
 * made inside the game: the peer-certificate handler reached through
 * func_00627748 (vtable +0x8C) reports "no session" (2), "no handler" (3) or
 * the verifier's own code, and every one of those aborts the handshake.
 *
 * With PS3_MP_SCERT_ACCEPT=1 that handler's answer is forced to 0 (accepted).
 * The game's own success path then does all of the bookkeeping -- connection
 * state, consumed length, peer identity -- so nothing here has to fake it.
 * Off by default: without the variable the offline game and the stock
 * verification are exactly as shipped.
 *
 * Replaces nothing. It only ever turns a rejection into an acceptance, so a
 * hook left enabled by accident cannot make a real server check stricter. */
extern "C" int rfom_mp_scert_accept(void)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("PS3_MP_SCERT_ACCEPT"); en = (e && *e && atoi(e) != 0) ? 1 : 0; }
    return en;
}
/* RFOM_MP_TRACE=1 (tools\mp\trace_run.bat): the multiplayer research logs below
 * (logs\mp_*.log) and the lobby state poller. Off by default, online or not, so
 * a normal run writes none of them and starts no extra thread. */
static int rfom_mp_trace(void)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_MP_TRACE"); en = (e && *e && atoi(e) != 0) ? 1 : 0; }
    return en;
}
/* The SCERT handshake trace: what the read pump, the dispatch and the message
 * handler actually do, from the first byte of our reply to the client's next
 * send. Only with RFOM_MP_TRACE, so a normal game writes nothing and opens no
 * file.
 *
 * Two things learned the hard way are built in:
 *  - The idle pump calls back every ~31 ms with identical numbers. Logging
 *    every call used up the old 600-line budget inside 18 s, so the part that
 *    matters (what happened after the reply) was always cut off. A repeat of
 *    the same values for the same kind is now counted instead of written, and
 *    the count is reported on the line that follows it.
 *  - The budget still stops the file growing without bound, but it counts
 *    *distinct* events (4000 of them), and it writes a final "capped" line, so
 *    a truncated trace says so instead of just ending.
 *
 * kinds, and what each field is (see the call sites, one line each):
 *   1 func_00627748 accept verdict        a=status b=this Ea c=arg Ea
 *   2 func_00651FEC per connection        a=conn b=[+0x430] c=[+0x444] d=[+0x44C]
 *   3 func_00651FEC exit status           a=status b=arg
 *   4 func_0062B9D0 dispatching a record  a=type b=[session+8] c=msg_len d=entry Ea
 *   5 func_00651FEC called with           a=arg
 *   6 func_0062B9D0 returning            a=status b=queue head c=[session+8]
 *   7 record with no dispatch arm         a=type b=[session+8] c=entry Ea
 *
 * Values that are not meaningful for a kind are 0; a queue head or session Ea
 * of 0xFFFFFFFF means "not available here" (the caller had no session yet).
 *
 * Kept in one helper so the lifted-code hunks stay one line each. */
/* Resistance port (v178) diag: name the handler behind every dispatched record.
 * The dispatcher (loc_0062C434) does not use a static per-type table -- it calls
 * through a vtable slot at [TOC-0x4FD0]+0x40, chosen at runtime, so the handler
 * for a type cannot be read out of the lift. Logging the slot and the code
 * pointer it holds, once per dispatched record, makes llvm-symbolizer able to
 * name it. */
extern "C" void rfom_mp_disp_note(uint32_t type, uint32_t slot, uint32_t code)
{
    static FILE* f = NULL;
    if (!rfom_mp_trace()) return;
    if (!f) f = fopen("logs/mp_disp.log", "w");
    if (!f) return;
    fprintf(f, "type=0x%02X slot=0x%08X code=0x%08X\n", type & 0xFFu, slot, code);
    fflush(f);
}

static void rfom_mp_sess_dump(void);   /* v175, defined below */
/* v184: the game's own network debug log (func_001B7284 info / func_001B70C0
 * error, printf-style, fmt in r3) is compiled in but printed nowhere. Format it
 * host-side from the guest registers into logs/mp_game.log, so the client
 * narrates its own flow ("ConnectionStats::TicketLogin - ..."). Integer args
 * come from r4..r10, doubles from f1.. in order; %s reads a guest string. */
extern "C" void rfom_mp_glog(int err, ppu_context* ctx)
{
    static FILE* f = NULL; static int n = 0;
    char fmt[512], out[1024]; int fi = 0, gi = 4, fpi = 1; size_t o = 0; uint32_t p;
    if (!rfom_mp_trace()) return;
    if (++n > 4000) return;
    p = (uint32_t)ctx->gpr[3];
    if (!p) return;
    for (fi = 0; fi < 511; fi++) { uint8_t ch = vm_read8(p + (uint32_t)fi); fmt[fi] = (char)ch; if (!ch) break; }
    fmt[511] = 0;
    for (const char* s = fmt; *s && o < sizeof out - 64; s++) {
        if (*s != '%') { if (*s != '\n') out[o++] = *s; continue; }
        const char* spec = s++;
        while (*s && strchr("-+ #0123456789.lh", *s)) s++;
        if (!*s) break;
        char sp[16]; size_t sl = (size_t)(s - spec + 1); if (sl > 15) sl = 15;
        memcpy(sp, spec, sl); sp[sl] = 0;
        if (*s == '%') { out[o++] = '%'; continue; }
        if (*s == 's') {
            uint32_t a = gi <= 10 ? (uint32_t)ctx->gpr[gi++] : 0; int k;
            for (k = 0; a && k < 120 && o < sizeof out - 8; k++) { uint8_t ch = vm_read8(a + (uint32_t)k); if (!ch) break; out[o++] = (ch >= 32 && ch < 127) ? (char)ch : '?'; }
        } else if (*s == 'f' || *s == 'g' || *s == 'e') {
            double v = fpi <= 13 ? ctx->fpr[fpi++] : 0.0;
            o += (size_t)snprintf(out + o, sizeof out - o, "%g", v);
        } else {
            int64_t v = gi <= 10 ? (int64_t)ctx->gpr[gi++] : 0;
            if (*s == 'x' || *s == 'X' || *s == 'p') o += (size_t)snprintf(out + o, sizeof out - o, "0x%llX", (unsigned long long)(uint32_t)v);
            else if (*s == 'u') o += (size_t)snprintf(out + o, sizeof out - o, "%u", (uint32_t)v);
            else o += (size_t)snprintf(out + o, sizeof out - o, "%d", (int32_t)v);
        }
    }
    out[o] = 0;
    if (!f) f = fopen("logs/mp_game.log", "w");
    if (!f) return;
    fprintf(f, "t=%llu %s %s\n", (unsigned long long)GetTickCount64(), err ? "ERR " : "info", out);
    fflush(f);
}

extern "C" void rfom_mp_scert_note(int kind, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    /* per-kind state: the pump emits 2,1,3,2,1,3,... every ~31 ms, so
     * comparing against the previous line would collapse nothing. A repeat is
     * the same kind with the same four values as the last time *that kind* was
     * seen. */
    static FILE* f = NULL;
    static int budget = 4000;
    static int have[8], reps[8];
    static uint32_t va[8], vb[8], vc[8], vd[8];
    static unsigned long long vt[8];
    unsigned k;
    if (!rfom_mp_trace()) return;
    if (kind == 5) rfom_mp_sess_dump();   /* v175: game-session fields */
    k = (unsigned)kind & 7u;
    if (have[k] && va[k] == a && vb[k] == b && vc[k] == c && vd[k] == d) { reps[k]++; return; }
    if (!f) f = fopen("logs/mp_scert.log", "w");
    if (!f) return;
    if (have[k] && reps[k] > 0) {
        fprintf(f, "   ^ kind=%d a=0x%08X b=0x%08X c=0x%08X d=0x%08X repeated %d more times in %llu ms\n",
                kind, va[k], vb[k], vc[k], vd[k], reps[k],
                (unsigned long long)(GetTickCount64() - vt[k]));
    }
    reps[k] = 0;
    have[k] = 1; va[k] = a; vb[k] = b; vc[k] = c; vd[k] = d;
    vt[k] = GetTickCount64();
    if (budget <= 0) return;
    budget--;
    fprintf(f, "t=%llu kind=%d a=0x%08X b=0x%08X c=0x%08X d=0x%08X\n",
            vt[k], kind, a, b, c, d);
    if (budget == 0) {
        fprintf(f, "trace capped at 4000 distinct events -- the cap is a size guard in "
                   "rfom_mp_scert_note(); raise it deliberately\n");
    }
    fflush(f);
}
/* Resistance port (v174) diag: session window dump. rfom_mp_scert_note() only
 * receives four scalars and dedupes on them, which cannot answer "which record
 * type is the client waiting for" -- that lives in a field of the session
 * object and has to be found by difference. This entry point takes the session
 * base and prints [sess+0x00..0x4C] as 32-bit words. A window is suppressed
 * only when it is identical to the previous window at the same tag, so the log
 * stays readable while still showing every change.
 *
 * tags: 1 = func_00629D5C (the session message builder: this is where the
 *                            0x0B on the wire is written)
 *       2 = the 0x0062BEDC dispatcher arm (a record just arrived)
 *       3 = the pump exit (0x0062BC2C) */
/* Resistance port (v175) diag: the transport session's +0x430.. is NOT the
 * tick's object. func_00651FEC reads its session from a list rooted at the
 * global pointer slot 0x007861B0: [0x007861B0] -> +0x0 -> +0x1088. Those
 * fields (+0x430 countdown, +0x444, +0x44C, +0x49C) are what decides the next
 * message the client sends, so they are what has to be watched to find the
 * reply it is waiting for. Trigger: the pump-entry note (kind 5), which already
 * fires once per tick -- no new call site in the lift is needed for this. */
static void rfom_mp_dump_words(FILE* f, const char* what, uint32_t base,
                               uint32_t from, uint32_t to)
{
    uint32_t o;
    fprintf(f, "  %s @0x%08X:", what, base);
    for (o = from; o <= to; o += 4) fprintf(f, " %03X:%08X", o, vm_read32(base + o));
    fprintf(f, "\n");
}

/* Resistance port (v183) diag: the Medius app-message dispatch table.
 * RT 0x0A (SERVER_APP) -> [transport+0x50] = func_00650EF0 -> func_0065006C ->
 * func_0065D654, which reads class = payload[0], id = payload[1] and looks the
 * pair up via func_0065D5A0:
 *     base = [[TOC-0x4910]], nClasses = [[TOC-0x48F8]], nIds = [[TOC-0x48F4]]
 *     entry = base + (class * nIds + id) * 12
 * An entry is live when +0 or +8 is non-zero. Dumping the live entries names
 * every Medius message the client will accept, with its handler. Also logs the
 * connection_lobby.cpp manager ([0x10395D88]): +0x14 is the lobby state, +0x38C
 * the app callback the RT 0x1C relay ends in. */
static uint32_t rfom_mp_opd_code(uint32_t p)
{
    if (p >= 0x00700000u && p < 0x00800000u && !(p & 3u)) return vm_read32(p);
    return 0;
}

/* v183: connection_lobby state poller. The lobby tick (func_001BA7B8, a
 * switch on mgr+0x14) passes through short-lived states (0xB disconnect-MAS,
 * 0xC connect-MLS, 0xF connecting) inside one frame, which the 31 ms pump dump
 * cannot see. A host thread sampling every ~0.2 ms logs each change of
 * state/+0x18 (previous state)/+0x364 flags/+0x368 handle/+0x3C0 phase. */
static DWORD WINAPI rfom_mp_lobby_poll(LPVOID)
{
    FILE* f = fopen("logs/mp_lobby.log", "w");
    uint32_t last[9] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    /* Online-login tick func_002F6184 (r30 = [TOC-0x76B8] = 0x007479F0) keeps its
     * state at [[r30-0x7FFC]]: 5 = ticket requested (cb func_002F5468), 6 = Medius
     * request sent by func_002F5314 (cb func_002F54A4 -> TicketLogin), 0xB = error. */
    const uint32_t login_state_pp = 0x007479F0u - 0x7FFCu;
    /* RFOM_MP_WATCH=addr[:b|:w],... -- extra guest words/bytes logged on change,
     * so a new state variable needs no rebuild. Default width is a word. */
    uint32_t wa[16], wlast[16]; char wb[16]; int nw = 0;
    { const char* e = getenv("RFOM_MP_WATCH");
      while (e && *e && nw < 16) {
          char* end; unsigned long a = strtoul(e, &end, 16);
          if (end == e) break;
          wa[nw] = (uint32_t)a; wb[nw] = 0; wlast[nw] = 0xDEADBEEFu;
          if (*end == ':') { wb[nw] = (end[1] == 'b') ? 1 : (end[1] == 's') ? 2 : 0; end += 2; }
          nw++;
          e = (*end == ',') ? end + 1 : end;
      } }
    /* r30 of the lobby code = [TOC-0x79F4] = 0x007411D8:
     *   [r30-0x7F64] -> byte G  (DNS lookup pending; state 7 waits while != 0)
     *   [r30-0x7F68] -> char[16] resolved MLS/MAS IP
     * MediusConnect (func_006099A8) returns -15 when [[TOC-0x5860]] == 0. */
    const uint32_t r30 = 0x007411D8u, toc = 0x0078ACB8u;
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!f) return 0;
    for (;;) {
        uint32_t mgr = vm_read32(0x10395D88u), v[9];
        if (mgr >= 0x00100000u && !(mgr & 3u)) {
            uint32_t gptr = vm_read32(r30 - 0x7F64u), ipp = vm_read32(r30 - 0x7F68u);
            char ip[17], dns[33]; int k;
            v[0] = vm_read32(mgr + 0x14u);  v[1] = vm_read32(mgr + 0x18u);
            v[2] = vm_read32(mgr + 0x364u); v[3] = vm_read32(mgr + 0x368u);
            v[4] = vm_read32(mgr + 0x3C0u);
            v[5] = vm_read32(vm_read32(toc - 0x5860u));
            v[6] = gptr ? vm_read8(gptr) : 0xEEu;
            v[7] = vm_read32(mgr + 0x360u);
            { uint32_t lp = vm_read32(login_state_pp);
              v[8] = (lp >= 0x00010000u && !(lp & 3u)) ? vm_read32(lp) : 0xEEEEu; }
            if (memcmp(v, last, sizeof v)) {
                for (k = 0; k < 16; k++) { uint8_t c = ipp ? vm_read8(ipp + (uint32_t)k) : 0; ip[k] = (c >= 32 && c < 127) ? (char)c : (c ? '?' : 0); if (!c) break; } ip[k < 16 ? k : 16] = 0;
                for (k = 0; k < 32; k++) { uint8_t c = vm_read8(mgr + 0xCCu + (uint32_t)k); dns[k] = (c >= 32 && c < 127) ? (char)c : (c ? '?' : 0); if (!c) break; } dns[k < 32 ? k : 32] = 0;
                fprintf(f, "t=%llu state=0x%X prev=0x%X flags364=%08X conn368=0x%08X phase3C0=%u "
                           "libinit=0x%X dnsPending=%u ip='%s' dns='%s' port=%u login=0x%X\n",
                        (unsigned long long)GetTickCount64(), v[0], v[1], v[2], v[3], v[4],
                        v[5], v[6], ip, dns, v[7], v[8]);
                fflush(f);
                memcpy(last, v, sizeof v);
            }
            for (int w = 0; w < nw; w++) {
                if (wb[w] == 2) {   /* string: FNV hash of up to 128 printable bytes */
                    char sbuf[129]; uint32_t hsh = 2166136261u; int k;
                    for (k = 0; k < 128; k++) { uint8_t c = vm_read8(wa[w] + (uint32_t)k); if (!c) break;
                        sbuf[k] = (c >= 32 && c < 127) ? (char)c : '?'; hsh = (hsh ^ c) * 16777619u; }
                    sbuf[k] = 0;
                    if (hsh != wlast[w]) {
                        fprintf(f, "t=%llu watch %08X = \"%s\"\n", (unsigned long long)GetTickCount64(), wa[w], sbuf);
                        fflush(f); wlast[w] = hsh;
                    }
                    continue;
                }
                uint32_t x = wb[w] ? vm_read8(wa[w]) : vm_read32(wa[w]);
                if (x != wlast[w]) {
                    fprintf(f, "t=%llu watch %08X = 0x%X\n", (unsigned long long)GetTickCount64(), wa[w], x);
                    fflush(f); wlast[w] = x;
                }
            }
        }
        { LARGE_INTEGER li; li.QuadPart = -2000; /* 0.2 ms */
          if (tm) { SetWaitableTimer(tm, &li, 0, NULL, NULL, FALSE); WaitForSingleObject(tm, INFINITE); }
          else Sleep(0); }
    }
}

static void rfom_mp_medius_dump(FILE* f)
{
    static int poller = 0;
    if (!poller) { poller = 1; CreateThread(NULL, 0, rfom_mp_lobby_poll, NULL, 0, NULL); }
    static uint32_t prev_sum = 0, prev_mgr = 0xFFFFFFFFu;
    const uint32_t toc = 0x0078ACB8u;
    uint32_t base, ncls, nids, c, i, sum = 0, live = 0, mgr, mstate = 0, mcb = 0;
    base = vm_read32(vm_read32(toc - 0x4910u));
    ncls = vm_read32(vm_read32(toc - 0x48F8u));
    nids = vm_read32(vm_read32(toc - 0x48F4u));
    mgr  = vm_read32(0x10395D88u);
    if (mgr >= 0x00100000u && !(mgr & 3u)) { mstate = vm_read32(mgr + 0x14u); mcb = vm_read32(mgr + 0x38Cu); }
    if (base < 0x00100000u || (base & 3u) || ncls == 0 || ncls > 64 || nids == 0 || nids > 1024) {
        if (prev_mgr != mstate) {
            fprintf(f, "  medius: table not ready base=0x%08X ncls=%u nids=%u | lobby mgr=0x%08X state=0x%X cb38C=0x%08X\n",
                    base, ncls, nids, mgr, mstate, mcb);
            prev_mgr = mstate;
        }
        return;
    }
    for (c = 0; c < ncls; c++) for (i = 0; i < nids; i++) {
        uint32_t e = base + (c * nids + i) * 12u;
        uint32_t w0 = vm_read32(e), w4 = vm_read32(e + 4u), w8 = vm_read32(e + 8u);
        if (w0 || w8) { live++; sum = sum * 31u + (c << 16 | i) + w0 + w4 * 7u + w8 * 13u; }
    }
    if (sum == prev_sum && prev_mgr == mstate) return;
    fprintf(f, "  medius: lobby mgr=0x%08X state=0x%X cb38C=0x%08X(code 0x%08X)\n",
            mgr, mstate, mcb, rfom_mp_opd_code(mcb));
    prev_mgr = mstate;
    if (sum == prev_sum) return;
    prev_sum = sum;
    fprintf(f, "  medius: table base=0x%08X ncls=%u nids=%u live=%u\n", base, ncls, nids, live);
    for (c = 0; c < ncls; c++) for (i = 0; i < nids; i++) {
        uint32_t e = base + (c * nids + i) * 12u;
        uint32_t w0 = vm_read32(e), w4 = vm_read32(e + 4u), w8 = vm_read32(e + 8u);
        if (!(w0 || w8)) continue;
        fprintf(f, "    class=%u id=0x%02X (%3u)  +0=0x%08X(code 0x%08X) +4=0x%08X +8=0x%08X(code 0x%08X)\n",
                c, i, i, w0, rfom_mp_opd_code(w0), w4, w8, rfom_mp_opd_code(w8));
    }
}

static void rfom_mp_sess_dump(void)
{
    static uint32_t prev[128];
    static int have = 0;
    static FILE* f = NULL;
    uint32_t g1, g2, sess, w[128];
    int i, same = 1;
    g1 = vm_read32(0x007861B0u);
    if (g1 < 0x00001000u || (g1 & 3u)) return;
    g2 = vm_read32(g1);
    if (g2 < 0x00001000u || (g2 & 3u)) return;
    sess = vm_read32(g2 + 0x1088u);
    if (sess < 0x00001000u || (sess & 3u)) return;
    for (i = 0; i < 128; i++) w[i] = vm_read32(sess + 0x400u + 4u * (uint32_t)i);
    if (!f) f = fopen("logs/mp_sess_dump.log", "w");
    if (f) { rfom_mp_medius_dump(f); fflush(f); }
    if (have) { for (i = 0; i < 128; i++) if (prev[i] != w[i]) { same = 0; break; } }
    else same = 0;
    if (same) return;
    for (i = 0; i < 128; i++) prev[i] = w[i];
    have = 1;
    if (!f) f = fopen("logs/mp_sess_dump.log", "w");
    if (!f) return;
    fprintf(f, "t=%llu g1=0x%08X g2=0x%08X gamesess=0x%08X\n",
            (unsigned long long)GetTickCount64(), g1, g2, sess);
    rfom_mp_dump_words(f, "sess", sess, 0x400, 0x47C);
    rfom_mp_dump_words(f, "sess", sess, 0x480, 0x4FC);
    rfom_mp_dump_words(f, "sess", sess, 0x500, 0x57C);
    fflush(f);
}

extern "C" void rfom_mp_scert_win(int tag, uint32_t sess)
{
    /* v174: the fields the client's session tick func_00651FEC reads are at
     * +0x430/+0x444/+0x44C, so the window covers 0x00..0x4FC -- not 0x00..0x4C,
     * which was constant across every state and proved nothing. */
    enum { NW = 320 };            /* words: 0x000 .. 0x4FC */
    static uint32_t prev[8][NW];
    static int have[8];
    static FILE* wf = NULL;
    static uint32_t seq = 0;
    uint32_t w[NW];
    int i, same;
    if (!rfom_mp_trace()) return;
    if (sess < 0x00100000u || (sess & 3u)) return;
    tag &= 7;
    for (i = 0; i < NW; i++) w[i] = vm_read32(sess + 4u * (uint32_t)i);
    same = have[tag];
    for (i = 0; same && i < NW; i++) if (prev[tag][i] != w[i]) same = 0;
    if (same) return;
    for (i = 0; i < NW; i++) prev[tag][i] = w[i];
    have[tag] = 1;
    if (!wf) wf = fopen("logs/mp_scert_win.log", "w");
    if (!wf) return;
    fprintf(wf, "--- #%u tag=%d sess=0x%08X\n", seq++, tag, sess);
    for (i = 0; i < NW; i++) {
        if ((i & 15) == 0) fprintf(wf, "%04X:", i * 4);
        fprintf(wf, " %08X", w[i]);
        if ((i & 15) == 15) fprintf(wf, "\n");
    }
    fflush(wf);
}

/* GitHub R1 #52: surround still came up as stereo on some launches (0.4.3). The mixer's pan block
 * (TOC cell 0x6B6A48 in game.elf, 0x7841D8 in the front end) gets the surround channel mask
 * (+0x10 = 0xE7 for 5.1, 0xFF for 7.1) from the speaker-mode setter 0x520D9C / 0x51E9CC when the
 * sound setup sets the bus count, but a stale copy of the whole block taken while it was still
 * stereo (mask 0x42) can land after it: the config (+0xAC) says 8 channels, the pan block says 2,
 * and the session mixes front L/R only. Watch the block while the game runs; when the configured
 * surround mode and the mask disagree, run the game's own setter again. RFOM_SURROUND_WATCHDOG=0
 * turns this off. */
extern "C" uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                   uint64_t, uint64_t, uint64_t, uint64_t);
static void rfom_surround_watchdog_start(void)
{
    static volatile LONG started = 0;
    if (started || InterlockedExchange(&started, 1)) return;
    const char* e = getenv("RFOM_SURROUND_WATCHDOG");
    if (e && *e && atoi(e) == 0) return;
    struct Addr { uint32_t cfg_cell, pan_cell, cfg, pan, opd; };
    static const Addr tab[2] = { { 0x006B6A10u, 0x006B6A48u, 0x1035D480u, 0x1035D390u, 0x006AC9B0u },    /* game.elf */
                                 { 0x007841A0u, 0x007841D8u, 0x1041B000u, 0x1041AF10u, 0x007733A8u } };  /* EBOOT */
    static const Addr* a = nullptr;
    for (const Addr& t : tab)
        if (vm_read32(t.cfg_cell) == t.cfg && vm_read32(t.pan_cell) == t.pan) a = &t;
    if (!a) return;
    CreateThread(NULL, 0, [](LPVOID) -> DWORD {
        int fixes = 0;
        for (;;) {
            Sleep(100);
            const int sp = rfom_speaker_layout();
            if (sp != 6 && sp != 8) return 0;
            const uint32_t mode = vm_read32(a->cfg + 0xAC), want = mode == 8 ? 0xFFu : 0xE7u;
            if ((mode != 6 && mode != 8) || vm_read32(a->pan + 0x10) == want) continue;
            Sleep(50);   /* the setter may be mid-way on the game's thread */
            const uint32_t mode2 = vm_read32(a->cfg + 0xAC), m2 = vm_read32(a->pan + 0x10);
            if (mode2 != mode || m2 == want) continue;
            ppu_guest_call(a->opd, mode == 8 ? 3 : 2, 0, 0, 0, 0, 0, 0, 0);
            fprintf(stderr, "[audio] surround channel mask lost (0x%X, %u ch configured) -- re-applied (surround watchdog)%c",
                    m2, mode, 10);
            char l[128]; snprintf(l, sizeof l, "watchdog: mask 0x%X with mode %u -> re-applied, now 0x%X", m2, mode,
                                  vm_read32(a->pan + 0x10));
            snd_log(l);
            if (++fixes >= 50) return 0;
            Sleep(1000);
        }
    }, NULL, 0, NULL);
}

extern "C" void rfom_snd_note(int kind, uint32_t v, uint32_t lr, uint32_t extra)
{
    static volatile LONG cnt[8];
    rfom_surround_watchdog_start();
    if (kind == 2) s_snd_slot = extra;
    /* GitHub R1 #39 / #52: surround came up as plain stereo at random (about 1 launch in 4 under
     * CPU load). The sound engine's init sets a stereo bus count (2) before the sound setup sets the
     * real one, and a stale copy of the mixer's channel-mask block taken in that window can be written
     * back after the surround setup -- the session then mixes L/R only. With a surround layout
     * configured, that first stereo bus count is set to the surround one instead, so no stereo state
     * ever exists to be written back. RFOM_SURROUND_INIT_FIX=1 turns this on. Off by default since
     * #52 (0.4.3): it did not stop the write-back -- the mixer's own init still selects stereo from
     * the first bus count before this runs -- and with it on the mask was lost on 9 of 15 forced-5.1/7.1
     * York launches (1 of 11 with it off); the surround watchdog above repairs the mask either way. */
    if (kind == 1) {
        static volatile LONG first = 0;
        static int on = -1;
        if (on < 0) { const char* e = getenv("RFOM_SURROUND_INIT_FIX"); on = (e && *e) ? atoi(e) != 0 : 0; }
        const bool is_first = InterlockedExchange(&first, 1) == 0;
        const int sp = (on && is_first && v == 2 && extra) ? rfom_speaker_layout() : 0;
        if (sp == 6 || sp == 8) {
            const uint32_t nb = sp == 8 ? 0x10u : 0x8u;
            vm_write16(extra, (uint16_t)nb);
            fprintf(stderr, "[audio] early stereo bus count -> %u ch (surround init fix)%c", (unsigned)sp, 10);
            v = nb;
        }
    }
    if (InterlockedIncrement(&cnt[kind & 7]) > 24) return;
    char line[160], nm[32] = "";
    static const char* const kn[8] = { "?", "busCount(515E4C)", "selectLayout(51E738)", "speakerGetter(D316C) raw",
                                       "audioOutSetup(D2FFC) enter", "?", "soundSetup(D37B0) enter", "?" };
    if (kind == 2) snd_layout_name(v, nm, sizeof nm);
    snprintf(line, sizeof line, "%s v=0x%X lr=0x%X %s", kn[kind & 7], v, lr, nm);
    snd_log(line);
}
extern "C" void rfom_snd_mode(int surround, double c_pct, double nan_pct)
{
    static int n = 0, last = -1;
    if (n >= 40 && surround == last) return;
    n++; last = surround;
    char nm[32] = "";
    if (s_snd_slot) snd_layout_name(vm_read32(s_snd_slot), nm, sizeof nm);
    /* the mixer's speaker state: cfg (0x6B6A10) +0xA4 channels / +0xAC mode, pan block (0x6B6A48) +4/+8
     * counts, +0xC mask in use, +0x10 mask asked for; bus flag (0x6B6750) */
    const uint32_t cfg = vm_read32(0x006B6A10), pan = vm_read32(0x006B6A48), fl = vm_read32(0x006B6750);
    char line[256];
    if (cfg != 0x1035D480u || pan != 0x1035D390u)   /* game.elf only (the front end has other addresses) */
        snprintf(line, sizeof line, "mode %s C=%.0f%% NaN=%.2f%% layout-in-use=%s",
                 surround ? "surround" : "STEREO", c_pct, nan_pct, nm);
    else
        snprintf(line, sizeof line, "mode %s C=%.0f%% NaN=%.2f%% layout-in-use=%s ch=%u mode=%u pan=%u/%u mask=0x%X/0x%X flag=0x%X",
                 surround ? "surround" : "STEREO", c_pct, nan_pct, nm, vm_read32(cfg + 0xA4), vm_read32(cfg + 0xAC),
                 vm_read32(pan + 4), vm_read32(pan + 8), vm_read32(pan + 0xC), vm_read32(pan + 0x10), (unsigned)vm_read16(fl));
    snd_log(line);
}
/* Resistance port (v145): guest setjmp/longjmp. Both ELFs carry Lua, whose
 * protected calls (pcall, the menus' script calls) setjmp and whose errors
 * longjmp back. Lifted, the guest longjmp only RESTORED REGISTERS and then
 * returned into luaD_throw -- which went on into its "no handler" branch
 * with r3 = the jump buffer, read G(L) from garbage, called a NULL panic
 * function and exited the process. That is the main menu's Location Select:
 * a script error there (handled on a PS3) closed the game every time.
 * Now each lifted setjmp call site does a HOST setjmp in its own frame
 * (rfom_jb_arm registers it under the guest buffer address), and the lifted
 * longjmp, after restoring the guest registers, host-longjmps to it. Entries
 * are per thread; a new setjmp drops entries from frames at or below its
 * guest stack pointer (frames that have returned). */
#include <setjmp.h>
namespace {
struct RfomJb { uint32_t ea, sp; int depth, vsp; jmp_buf env; };
thread_local RfomJb t_jb[64];
thread_local int t_jb_n = 0;
thread_local int t_jb_land = -1;   /* entry being landed on */
}
/* ppu_loader.cpp: the indirect-call nesting count and vcall stack pointer --
 * host bookkeeping of the frames a longjmp skips, put back as they were at
 * the setjmp. */
extern "C" int* ps3_ppu_dispatch_depth_slot(void);
extern "C" int* ps3_ppu_vcall_sp_slot(void);
extern "C" jmp_buf* rfom_jb_arm(ppu_context* ctx)
{
    const uint32_t ea = ((uint32_t)ctx->gpr[3] + 15u) & ~15u;
    const uint32_t sp = (uint32_t)ctx->gpr[1];
    while (t_jb_n > 0 && t_jb[t_jb_n - 1].sp <= sp) t_jb_n--;
    if (t_jb_n >= 64) {   /* cannot happen with sane nesting; keep the newest */
        memmove(&t_jb[0], &t_jb[1], sizeof(RfomJb) * 63); t_jb_n = 63;
    }
    RfomJb* e = &t_jb[t_jb_n++];
    e->ea = ea; e->sp = sp;
    e->depth = *ps3_ppu_dispatch_depth_slot(); e->vsp = *ps3_ppu_vcall_sp_slot();
    return &e->env;
}
/* The Lua error the longjmp carries. The only setjmp site is luaD_rawrunprotected (both ELFs: L
 * stored at sp+0x2E0 as a doubleword); the error object is at L->top - 1 (Lua 5.0, 32-bit: L->top at
 * +8, TObject {int tt; Value} = 8 bytes, TString len at +12, data at +16). Read under SEH: a guess
 * that is wrong must not take the game down. */
static uint32_t jb_be32(uint32_t ea)
{
    const uint8_t* q = vm_base + ea;
    return (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3];
}
static int jb_lua_error(uint32_t sp, char* out, int cap)
{
    out[0] = 0;
    if (!vm_base) return 0;
    __try {
        const uint32_t L = jb_be32(sp + 0x2E4), top = L ? jb_be32(L + 8) : 0;
        if (!L || top < 8 || jb_be32(top - 8) != 4 /* LUA_TSTRING */) return 0;
        const uint32_t ts = jb_be32(top - 4), len = ts ? jb_be32(ts + 12) : 0;
        if (!ts || !len || len > 4096) return 0;
        int n = 0;
        for (uint32_t i = 0; i < len && n < cap - 1; i++) {
            const uint8_t c = vm_base[ts + 16 + i];
            out[n++] = (c >= 32 && c < 127) ? (char)c : ' ';
        }
        out[n] = 0;
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
        return 0;
    }
}
extern "C" void rfom_jb_landed(ppu_context* ctx)
{
    if (t_jb_land >= 0 && t_jb_land < t_jb_n) {
        *ps3_ppu_dispatch_depth_slot() = t_jb[t_jb_land].depth;
        *ps3_ppu_vcall_sp_slot() = t_jb[t_jb_land].vsp;
    }
    t_jb_land = -1;
    static volatile LONG n = 0;
    const LONG k = InterlockedIncrement(&n);
    if (k <= 48) {
        char msg[200];
        jb_lua_error((uint32_t)ctx->gpr[1], msg, sizeof msg);
        fprintf(stderr, "[setjmp] guest longjmp landed (r3=%llu lr=0x%08llX sp=0x%08llX) -- script error handled%s%s%s%c",
                (unsigned long long)ctx->gpr[3], (unsigned long long)ctx->lr, (unsigned long long)ctx->gpr[1],
                msg[0] ? ": \"" : "", msg, msg[0] ? "\"" : "", 10);
        if (k == 48) fprintf(stderr, "[setjmp] (no more script error lines)%c", 10);
    }
}
extern "C" void rfom_jb_jump(ppu_context* ctx, uint32_t buf_ea)
{
    for (int i = t_jb_n - 1; i >= 0; i--) {
        if (t_jb[i].ea != buf_ea) continue;
        t_jb_n = i + 1;
        t_jb_land = i;
        longjmp(t_jb[i].env, 1);
    }
    static volatile LONG n = 0;
    if (InterlockedIncrement(&n) <= 8)
        fprintf(stderr, "[setjmp] guest longjmp to 0x%08X with no live setjmp frame -- returning (old behaviour)%c",
                buf_ea, 10);
    (void)ctx;
}
/* Resistance port (v148/v149): direct mouse look -- see cellPad.c.
 * The player look code func_002A4D14 turns the right stick into rates,
 * player+976 (pitch) and +980 (yaw), and integrates them at 0x2A5060..0x2A50B8
 * into pitch (+864, clamped afterwards) and yaw (+868, wrapped).
 *  rfom_mouselook_pre (0x2A5060, before the integration): checks the turn
 *    direction the game derived from the stick the mouse emulation fed it --
 *    that is how the game's own invert setting is followed -- and zeroes the
 *    two rates, so the stick no longer turns the view.
 *  rfom_mouselook (0x2A50B8, after it, before the clamps): adds the mouse
 *    counts since the last frame to yaw and pitch.
 * The directions start from mouselook.cfg (written whenever they change;
 * defaults: the ones measured on this setup) and follow the game if it ever
 * disagrees for 15 frames running, e.g. after flipping invert in the options.
 * The game's controller sensitivity (0-9) scales it too (rfom_ml_game_sens). */
extern "C" volatile long g_ml_mode, g_kbm_ml_dx, g_kbm_ml_dy;
extern "C" volatile int g_kbm_wheel_look_off;
extern "C" volatile double g_ml_deg_per_count;
extern "C" volatile double g_ml_sens_y;   /* cellPad.c PAD_MOUSE_SENS_Y */
extern "C" volatile int g_ml_invert_y, g_ml_fed_rx, g_ml_fed_ry, g_kbm_capture, g_ml_rs_keys;
extern "C" volatile ULONGLONG g_ml_kbm_ms;
extern "C" volatile uint32_t g_rfom_opts_ea;
/* v151: is the right stick the mouse right now? (not a controller, not the look keys) */
static int ml_stick_is_mouse(void) { return !g_ml_rs_keys && GetTickCount64() - g_ml_kbm_ms < 200; }
static float ml_rdf(uint32_t a) { uint32_t w = vm_read32(a); float f; memcpy(&f, &w, 4); return f; }
static void ml_wrf(uint32_t a, float f) { uint32_t w; memcpy(&w, &f, 4); vm_write32(a, w); }
static int s_ml_sx = 0, s_ml_sy = 0;          /* yaw / pitch direction per positive count */
static int s_ml_bad_x = 0, s_ml_bad_y = 0;
static ULONGLONG s_ml_last = 0;
static void ml_save(void)
{
    FILE* f = fopen("mouselook.cfg", "w");
    if (f) { fprintf(f, "yaw_sign = %d\npitch_sign = %d\n", s_ml_sx, s_ml_sy); fclose(f); }
}
static void ml_load(void)
{
    if (s_ml_sx) return;
    s_ml_sx = -1; s_ml_sy = 1;   /* measured on this setup (v148 run) */
    FILE* f = fopen("mouselook.cfg", "r");
    if (f) { char l[128]; int v;
        while (fgets(l, sizeof l, f)) {
            if (sscanf(l, " yaw_sign = %d", &v) == 1 && (v == 1 || v == -1)) s_ml_sx = v;
            if (sscanf(l, " pitch_sign = %d", &v) == 1 && (v == 1 || v == -1)) s_ml_sy = v;
        }
        fclose(f); }
    fprintf(stderr, "[mouselook] direct mouse look: yaw %d, pitch %d%c", s_ml_sx, s_ml_sy, 10);
}
static void ml_check(int fed, float rate, int* sign, int* bad, const char* what)
{
    if (!(fed >= 16 || fed <= -16) || !(rate > 1e-5f || rate < -1e-5f)) return;
    const int s = ((fed > 0) == (rate > 0)) ? 1 : -1;
    if (s == *sign) { *bad = 0; return; }
    if (++*bad >= 15) {
        *sign = s; *bad = 0; ml_save();
        fprintf(stderr, "[mouselook] %s direction now %d (following the game's setting)%c", what, s, 10);
    }
}
/* v149 diag: the profile options block the look code reads its invert
 * flags from ([player+16016]+6848 -> bytes +72/+73/+116); log it when it
 * changes, to find the 0-9 sensitivity byte. */
static void ml_opts_watch(uint32_t player)
{
    const uint32_t c = vm_read32(player + 16016); if (!c) return;
    const uint32_t o = vm_read32(c + 6848); if (!o) return;
    static uint8_t last[160]; static int have = 0, n = 0;
    uint8_t cur[160]; for (int i = 0; i < 160; i += 4) { uint32_t w = vm_read32(o + i); cur[i] = w >> 24; cur[i+1] = w >> 16; cur[i+2] = w >> 8; cur[i+3] = w; }
    if (have && !memcmp(cur, last, sizeof cur)) return;
    if (n++ < 40) {
        FILE* f = fopen("logs\\mlopts.txt", have ? "a" : "w");
        if (f) { fprintf(f, "t=%llu opts@0x%08X:", (unsigned long long)GetTickCount64(), o);
                 for (int i = 0; i < 160; i++) fprintf(f, "%s%02X", (i % 16) ? "" : " |", cur[i]);
                 fputc(10, f); fclose(f); }
    }
    memcpy(last, cur, sizeof last); have = 1;
}
extern "C" volatile unsigned long long g_rfom_play_ms;
extern "C" volatile unsigned long g_rfom_play_frames;
extern "C" volatile int g_rfom_pause_ui;
extern "C" volatile int g_rfom_space_start;
/* Issue #14: hooked into three vehicle input functions (game.json), at the
 * point each reads the driver's pad slot. Identified by what they read:
 *   kind 0  func_00438600 @0x438918  LU-P Lynx: throttle / brake from buttons
 *           (R2 / L2), steering from the sticks -- the only one used.
 *   kind 1  func_0043E4D0 @0x43E528  drives from the left stick only.
 *   kind 2  func_0044CCD8 @0x44CF7C  tank type: left stick drive + right stick
 *           turret (the mouse slews it, #9) -- W/S/A/D must stay as they are.
 * While kind 0 keeps firing for the keyboard player, cellPad.c lets W/S/A/D
 * drive (kbm_drive.h). In split screen only the mouse player's controller
 * counts (g_rfom_opts_ea, as in rfom_use_begin). */
extern "C" volatile unsigned long long g_rfom_drive_ms;
extern "C" volatile uint32_t g_rfom_opts_ea;
extern "C" void rfom_drive_note(uint32_t hero, int kind)
{
    if (!hero || hero >= 0xF0000000u) return;
    static int logged[3];
    if (kind >= 0 && kind < 3 && !logged[kind]) { logged[kind] = 1;
        fprintf(stderr, "[drive] vehicle input kind %d running (hero 0x%08X)%s\n", kind, hero, kind ? "" : ": W/S/A/D drive"); }
    if (kind != 0) return;
    const uint32_t ctrl = vm_read32(hero + 0x3E90);
    if (!ctrl || ctrl >= 0xF0000000u) return;
    if (g_rfom_opts_ea && vm_read32(ctrl + 0x1AC0) != g_rfom_opts_ea) return;
    g_rfom_drive_ms = GetTickCount64();
}
/* R1 tank turret with the mouse. The tank input code (kind 2, func_0044CCD8)
 * turns the turret through a slew rate at [tank+0x4EC] (rad/s): right stick X
 * accelerates it at 1.8 rad/s^2 up to 0.9 rad/s x deflection, and it brakes at
 * 4 rad/s^2 when let go. Then func_0044A3C4 stops it on a collision and
 * 0x44E428 integrates it (rate x frame time) into the turret angles. A mouse
 * flick was a short stick deflection, so it barely turned the turret.
 *  rfom_tank_mouse_pre (0x44D2D8, before the rate code): for the keyboard/mouse
 *    driver, hides the stick X from the rate code, and takes back the rate set
 *    on the previous frame.
 *  rfom_tank_mouse_apply (0x44D3A8, after it): sets the rate to this frame's
 *    mouse angle / frame time, so the game's own collision check and
 *    integration turn the turret by exactly that angle.
 * The angle is the on-foot look's (mouse_degrees_per_count x mouse_sensitivity
 * x the game's sensitivity) x mouse_tank_sensitivity (controls.txt). Its
 * direction follows the stick's: until a mouse move shows how the game reads
 * the stick the mouse feeds, the stick turns the turret as before.
 * RFOM_TANK_MOUSE=0: the old stick behaviour. */
static int s_tank_en = -1, s_tank_dir = 0, s_tank_dir_ok = 0, s_tank_dir_bad = 0;
static uint32_t s_tank_obj = 0, s_tank_act = 0, s_tank_inj_obj = 0, s_tank_inj = 0;
static ULONGLONG s_tank_ms = 0, s_tank_apply_ms = 0;
static double s_tank_sens = 1.0, s_tank_carry = 0.0;
static int ml_coop_recent(void);
static double tank_sens_load(void)
{
    double s = 1.0;
    FILE* f = fopen("controls.txt", "r");
    if (f) { char l[256];
        while (fgets(l, sizeof l, f)) {
            if (char* h = strchr(l, '#')) *h = 0;
            char* eq = strchr(l, '='); if (!eq) continue;
            *eq = 0; char k[64]; double v;
            if (sscanf(l, " %63s", k) == 1 && !_stricmp(k, "mouse_tank_sensitivity") &&
                sscanf(eq + 1, " %lf", &v) == 1 && v >= 0.05 && v <= 10.0) s = v;
        }
        fclose(f); }
    return s;
}
/* the mouse turns the turret of this tank this frame (and the frame just before) */
static int tank_mouse_owns(uint32_t tank) { return tank && tank == s_tank_obj && GetTickCount64() - s_tank_ms < 200; }
extern "C" int rfom_tank_mouse_pre(uint32_t tank, uint32_t hero, double rx)
{
    if (s_tank_inj_obj == tank && s_tank_inj) {
        const uint32_t cur = vm_read32(tank + 0x4EC);
        if (cur == s_tank_inj) vm_write32(tank + 0x4EC, 0);
        else if (!cur) s_tank_carry = 0.0;   /* stopped by a collision: drop what is left */
        s_tank_inj = 0; s_tank_inj_obj = 0;
    }
    if (s_tank_act == tank) s_tank_act = 0;
    if (s_tank_en < 0) { const char* e = getenv("RFOM_TANK_MOUSE"); s_tank_en = (e && atoi(e) == 0) ? 0 : 1;
        if (!s_tank_en) fprintf(stderr, "[tank] mouse turret mode off (RFOM_TANK_MOUSE=0): the mouse slews it like the stick\n"); }
    if (!s_tank_en || !g_ml_mode || !hero || hero >= 0xF0000000u || !g_kbm_capture || !ml_stick_is_mouse()) return 0;
    const uint32_t ctrl = vm_read32(hero + 0x3E90);
    if (!ctrl || ctrl >= 0xF0000000u) return 0;
    if (g_rfom_opts_ea && vm_read32(ctrl + 0x1AC0) != g_rfom_opts_ea) return 0;   /* split screen: not the mouse player */
    /* split screen before the mouse player is known (g_rfom_opts_ea not set yet): leave it to the stick */
    { static struct { uint32_t h; ULONGLONG ms; } th[4]; static int coop = 0;
      const ULONGLONG t = GetTickCount64(); int me = -1, old = 0, other = 0;
      for (int i = 0; i < 4; i++) {
          if (th[i].h == hero) me = i;
          else if (th[i].h && t - th[i].ms < 1000) other = 1;
          if (th[i].ms < th[old].ms) old = i;
      }
      if (me < 0) { me = old; th[me].h = hero; }
      th[me].ms = t;
      if (g_rfom_opts_ea) coop = 0;
      else if (other || ml_coop_recent()) coop = 1;   /* stays on until the mouse player is known */
      if (coop) return 0; }
    /* stick direction: the deflection the mouse fed vs what the game read */
    const int fed = g_ml_fed_rx;
    if ((fed >= 48 || fed <= -48) && (rx > 0.01 || rx < -0.01)) {
        const int s = ((fed > 0) == (rx > 0)) ? 1 : -1;
        if (!s_tank_dir) { if (s_tank_dir_ok * s >= 0) s_tank_dir_ok += s; else s_tank_dir_ok = s;
                           if (s_tank_dir_ok >= 2 || s_tank_dir_ok <= -2) s_tank_dir = s; }
        else if (s == s_tank_dir) s_tank_dir_bad = 0;
        else if (++s_tank_dir_bad >= 15) { s_tank_dir = s; s_tank_dir_bad = 0;
            fprintf(stderr, "[tank] mouse turret direction now %d (following the stick)\n", s); }
    }
    if (!s_tank_dir) return 0;
    const ULONGLONG now = GetTickCount64();
    if (tank != s_tank_obj || now - s_tank_ms > 1000) {
        s_tank_sens = tank_sens_load(); s_tank_carry = 0.0;
        static int n = 0;
        if (n++ < 20) fprintf(stderr, "[tank] mouse turret mode on (tank 0x%08X): %.4f deg/count x game sensitivity x %.2f (mouse_tank_sensitivity), direction %d\n",
                              tank, (double)g_ml_deg_per_count, s_tank_sens, s_tank_dir);
    }
    s_tank_obj = tank; s_tank_ms = now; s_tank_act = tank;
    return 1;
}
extern "C" void rfom_tank_mouse_apply(uint32_t tank, uint32_t hero, uint32_t toc)
{
    if (!tank || s_tank_act != tank || !hero) return;
    const ULONGLONG now = GetTickCount64();
    long dx = InterlockedExchange(&g_kbm_ml_dx, 0);
    /* counts from while the tank code was not running (pause, menus, cutscenes) are dropped */
    if (now - s_tank_apply_ms > 150) { dx = 0; s_tank_carry = 0.0; }
    s_tank_apply_ms = now;
    /* frame time as the game integrates the rate (func_001EAE48): [timer+4] x [[tank+0x24]+0xD0] */
    const uint32_t timer = vm_read32(toc - 0x7F3Cu), body = vm_read32(tank + 0x24);
    const double ft = (timer && body) ? (double)ml_rdf(timer + 4) * (double)ml_rdf(body + 0xD0) : 0.0;
    if (!(ft > 1e-5 && ft < 0.5)) { s_tank_carry = 0.0; return; }
    double gs = 1.0;   /* the game's controller sensitivity, as in rfom_mouselook */
    { const uint32_t ctrl = vm_read32(hero + 0x3E90);
      const uint32_t o = ctrl ? vm_read32(ctrl + 0x1AC0) : 0;
      if (o) { float sv = ml_rdf(o + 68); if (sv == sv) { if (sv < 0) sv = 0; if (sv > 1) sv = 1; gs = 0.5 + sv; } } }
    const float acc = ml_rdf(toc - 0x7DB8u);   /* the stick's acceleration (1.8): its sign is the turn direction per + deflection */
    const double sgn = (double)s_tank_dir * (acc < 0.0f ? -1.0 : 1.0);
    double a = s_tank_carry + sgn * (double)dx * g_ml_deg_per_count * gs * s_tank_sens * (3.14159265358979323846 / 180.0);
    if (!(a == a)) a = 0.0;
    const double lim = 0.6;   /* rad per frame at most; the rest follows on the next frames */
    const double step = a > lim ? lim : a < -lim ? -lim : a;
    s_tank_carry = a - step;
    if (s_tank_carry > 3.2) s_tank_carry = 3.2; else if (s_tank_carry < -3.2) s_tank_carry = -3.2;
    if (step == 0.0) return;
    const float rate = (float)(step / ft);
    uint32_t w; memcpy(&w, &rate, 4);
    vm_write32(tank + 0x4EC, w);
    s_tank_inj = w; s_tank_inj_obj = tank;
}
/* ---------------------------------------------------------------------------
 * Resistance port (v168): falling-through-the-floor detector + rescue key.
 * Player object (the pointer rfom_mouselook gets), found from a 30 s trace:
 *   +0x3E80/84/88  feet position x, height, y      (+0x340.. = eye, 1.7 above)
 *   +0xF0/F4/F8    velocity (copy at +0x110)        +0x1EB  1 = on the ground
 * The detector keeps the last 3 s of the player object; when the player drops
 * more than RFOM_FALL_M (default 6) below the last ground they stood on within
 * 3 s of leaving it, it writes logs\fall_<ms>.bin (same format as
 * player_trace.bin; only the newest RFOM_FALL_DUMPS, default 5, are kept;
 * 0 = no dump) and a line in the log. F4 puts the player back on the
 * last ground they stood on for at least half a second (about 1.5 s before
 * leaving it) -- usable any time, not only after a detected fall.
 * -------------------------------------------------------------------------*/
#define FALL_RING 270
static uint8_t  s_fall_ring[FALL_RING][16384];
static uint64_t s_fall_ring_t[FALL_RING];
static unsigned s_fall_ring_n;
typedef struct { float x, z, y; ULONGLONG t; } SafePos;
static SafePos s_safe[32]; static unsigned s_safe_n;
/* Each fall dump is ~4.4 MB: delete the oldest logs\fall_*.bin until at most
 * `keep` remain (RFOM_FALL_DUMPS=<n>, default 5; 0 = log line only, no dump). */
static void fall_dumps_prune(int keep)
{
    struct Dump { FILETIME t; char name[MAX_PATH]; };
    std::vector<Dump> v;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("logs\\fall_*.bin", &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        Dump d; d.t = fd.ftLastWriteTime; snprintf(d.name, sizeof d.name, "logs\\%s", fd.cFileName);
        v.push_back(d);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if ((int)v.size() <= keep) return;
    std::sort(v.begin(), v.end(), [](const Dump& a, const Dump& b) { return CompareFileTime(&a.t, &b.t) < 0; });
    for (size_t i = 0; i + (size_t)keep < v.size(); i++) DeleteFileA(v[i].name);
}
static void fall_watch(uint32_t player)
{
    if (!player) return;
    static int on = -1; static float lim = 6.0f;
    if (on < 0) { const char* e = getenv("RFOM_FALL_M"); lim = e ? (float)atof(e) : 6.0f; on = lim > 0.0f; }
    const ULONGLONG now = GetTickCount64();
    const float fx = ml_rdf(player + 0x3E80), fz = ml_rdf(player + 0x3E84), fy = ml_rdf(player + 0x3E88);
    const int ground = vm_read8(player + 0x1EB) == 1;
    if (!(fz == fz) || fabsf(fz) > 1e5f) return;
    /* v183: snap guard. Grimsby fall capture: at the top of a jump (no hitch,
     * ~95 fps) the feet height went 76.80 -> -0.39 in ONE frame with x/y
     * unchanged; the game's ground probe (+0x24) read -5000 = no hit that
     * frame and +0x114 = the implied -7296 m/s. Not a fall -- a bad snap. A
     * vertical jump of more than 8 m between consecutive frames with under
     * 1.5 m of horizontal motion puts feet + eye back where they were and
     * zeroes vertical speed. Gives up after 20 frames in a row (a real
     * teleport). RFOM_SNAP_GUARD=0 off. */
    {
        static int sg = -1; if (sg < 0) { const char* e = getenv("RFOM_SNAP_GUARD"); sg = e ? atoi(e) : 1; }
        static float px, pz, py, pex, pez, pey; static ULONGLONG pt = 0; static int streak = 0; static unsigned nlog = 0;
        const float ex = ml_rdf(player + 0x340), ez = ml_rdf(player + 0x344), ey = ml_rdf(player + 0x348);
        if (sg && pt && now - pt < 200 && !g_rfom_scripted && streak < 20 &&
            fabsf(fz - pz) > 8.0f && fabsf(fx - px) < 1.5f && fabsf(fy - py) < 1.5f) {
            streak++;
            ml_wrf(player + 0x3E80, px); ml_wrf(player + 0x3E84, pz); ml_wrf(player + 0x3E88, py);
            ml_wrf(player + 0x340, pex); ml_wrf(player + 0x344, pez); ml_wrf(player + 0x348, pey);
            ml_wrf(player + 0xF4, 0.0f); ml_wrf(player + 0x114, 0.0f);
            if (nlog++ < 50) fprintf(stderr, "[fall] snap blocked: height %.2f -> %.2f in one frame at %.2f %.2f (probe %.1f), restored\n",
                                     (double)pz, (double)fz, (double)px, (double)py, (double)ml_rdf(player + 0x24));
            pt = now;
            return;
        }
        if (fabsf(fz - pz) <= 8.0f) streak = 0;
        px = fx; pz = fz; py = fy; pex = ex; pez = ez; pey = ey; pt = now;
    }
    static ULONGLONG ground_since = 0, left_ground = 0; static float last_ground_z = 0.0f; static int was_ground = 0;
    static ULONGLONG last_safe = 0, fired_at = 0;
    if (ground) {
        if (!was_ground) ground_since = now;
        last_ground_z = fz;
        if (now - ground_since > 500 && now - last_safe > 250) {
            s_safe[s_safe_n % 32] = { fx, fz, fy, now }; s_safe_n++; last_safe = now;
        }
    } else if (was_ground) left_ground = now;
    was_ground = ground;
    /* ring of the whole object, every other frame */
    static unsigned tick = 0;
    if (on && (++tick & 1)) {
        uint8_t* b = s_fall_ring[s_fall_ring_n % FALL_RING];
        for (uint32_t i = 0; i < 16384; i += 4) { const uint32_t w = vm_read32(player + i);
            b[i] = (uint8_t)(w >> 24); b[i+1] = (uint8_t)(w >> 16); b[i+2] = (uint8_t)(w >> 8); b[i+3] = (uint8_t)w; }
        s_fall_ring_t[s_fall_ring_n % FALL_RING] = now; s_fall_ring_n++;
    }
    if (on && !ground && left_ground && now - left_ground < 3000 && fz < last_ground_z - lim && now - fired_at > 10000) {
        fired_at = now;
        static int keep = -1;
        if (keep < 0) { const char* e = getenv("RFOM_FALL_DUMPS"); keep = (e && *e) ? atoi(e) : 5; if (keep < 0) keep = 0; }
        char fn[64]; snprintf(fn, sizeof fn, "logs\\fall_%llu.bin", (unsigned long long)now);
        if (keep) fall_dumps_prune(keep - 1);
        else snprintf(fn, sizeof fn, "no dump (RFOM_FALL_DUMPS=0)");
        FILE* f = keep ? fopen(fn, "wb") : nullptr;
        if (f) {
            const unsigned cnt = s_fall_ring_n < FALL_RING ? s_fall_ring_n : FALL_RING;
            for (unsigned k = s_fall_ring_n - cnt; k < s_fall_ring_n; k++) {
                const uint64_t ms = s_fall_ring_t[k % FALL_RING]; const uint32_t hdr[2] = { player, 0 };
                fwrite(&ms, 8, 1, f); fwrite(hdr, 4, 2, f); fwrite(s_fall_ring[k % FALL_RING], 1, 16384, f);
            }
            fclose(f);
        }
        fprintf(stderr, "[fall] player dropped %.1f below the ground it left %llu ms ago (at %.2f %.2f %.2f) -> %s. F4 = back to safe ground\n",
                (double)(last_ground_z - fz), (unsigned long long)(now - left_ground), (double)fx, (double)last_ground_z, (double)fy, fn);
    }
    /* F4: rescue */
    static int f4was = 0; const int f4 = (GetAsyncKeyState(VK_F4) & 0x8000) != 0;
    if (f4 && !f4was && s_safe_n) {
        /* newest safe spot at least 1.5 s older than the moment ground was last left */
        const ULONGLONG ref = ground ? now : left_ground;
        int pick = -1;
        for (unsigned k = 0; k < 32 && k < s_safe_n; k++) {
            const unsigned i = (s_safe_n - 1 - k) % 32;
            if (s_safe[i].t + 1500 <= ref) { pick = (int)i; break; }
        }
        if (pick < 0) pick = (int)((s_safe_n - 1) % 32);
        const SafePos sp = s_safe[pick];
        const float ex = ml_rdf(player + 0x340) - fx, ez = ml_rdf(player + 0x344) - fz, ey = ml_rdf(player + 0x348) - fy;
        const float up = 0.3f;
        ml_wrf(player + 0x3E80, sp.x); ml_wrf(player + 0x3E84, sp.z + up); ml_wrf(player + 0x3E88, sp.y);
        ml_wrf(player + 0x340, sp.x + ex); ml_wrf(player + 0x344, sp.z + up + ez); ml_wrf(player + 0x348, sp.y + ey);
        for (uint32_t o : { 0xF0u, 0xF4u, 0xF8u, 0x110u, 0x114u, 0x118u }) ml_wrf(player + o, 0.0f);
        fprintf(stderr, "[fall] F4: back to %.2f %.2f %.2f (stood there %llu ms ago)\n",
                (double)sp.x, (double)sp.z, (double)sp.y, (unsigned long long)(now - sp.t));
    }
    f4was = f4;
}
static volatile LONG s_ptrace_armed;   /* v169c: Shift+F10 seen by the key thread (PORT_DEBUG_KEYS=1 only) */
static DWORD WINAPI ptrace_key_thread(LPVOID) {
    int kw = 0;
    for (;;) { const int k = (GetAsyncKeyState(VK_F10) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000);
               if (k && !kw) InterlockedExchange(&s_ptrace_armed, 1); kw = k; Sleep(20); }
}
static int ptrace_key_start() {
    const char* e = getenv("PORT_DEBUG_KEYS");
    if (e && atoi(e) > 0) { HANDLE h = CreateThread(NULL, 0, ptrace_key_thread, NULL, 0, NULL); if (h) CloseHandle(h); }
    return 0;
}
static int s_ptrace_key_init = ptrace_key_start();
static ULONGLONG s_ml_script_until;   /* v169: scripted camera active until (ms) */
/* GitHub #38: the game takes the player's control away with the word at
 * player+0x3F04 (func_002AC784): 1 = a script turns the view, 2 = a script
 * walks Hale (level openings, after cutscenes) with the look input zeroed.
 * The game itself ignores the stick unless it is 0 (func_002918A8), but the
 * mouse code only knew state 1: during state 2 it kept turning Hale while the
 * script walked him, and the direction auto-detect, fed the script's turns,
 * flipped the mouse axes. RFOM_SCRIPT_WALK_FIX=0 = old check (state 1 only). */
static ULONGLONG s_ml_lock_ms;   /* last frame the player's control was locked */
static int ml_player_locked(uint32_t player)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_SCRIPT_WALK_FIX"); en = e ? atoi(e) != 0 : 1; }
    if (!en) return vm_read8(player + 0x3F07) == 1;
    if (vm_read32(player + 0x3F04) == 0) return 0;
    const uint32_t g = vm_read32(0x006BD648u - 0x77E4u);   /* func_002918A8's override: control given back */
    const uint32_t p = g ? vm_read32(g - 0x7F5Cu) : 0;
    return !(p && vm_read32(p) == 1);
}
extern "C" volatile long g_rfom_split;   /* rsx_fsr.inc: split-screen co-op on (rfom_split_update) */
/* Split-screen co-op (GitHub #13): the look hooks run once per local player
 * object, and all the mouse state was global -- the mouse counts went to
 * whichever player's hook ran first, player 2's stick looked like a scripted
 * camera (pausing the mouse), and player 2's look rates were zeroed. With two
 * or more player objects in play, the direct mouse look only drives the one
 * whose look rates follow the stick the mouse feeds on port 0 (the keyboard /
 * mouse player); the others are left to the game. Until that is known the
 * mouse turns the view through the stick. RFOM_COOP_ML=0: the old behaviour. */
static struct { uint32_t obj; ULONGLONG seen; int score; } s_mlp[4];
static uint32_t s_ml_owner;
static int s_ml_owner_scored;   /* s_ml_owner was picked from the stick feed (split screen), not by default */
/* two or more player objects ran the look code in the last 5 s (split screen) */
static int ml_coop_recent(void)
{
    const ULONGLONG now = GetTickCount64(); int n = 0;
    for (int i = 0; i < 4; i++) if (s_mlp[i].obj && now - s_mlp[i].seen < 5000) n++;
    return n > 1;
}
static int ml_coop_owner(uint32_t player, float rp, float ry)
{
    static int en = -1; if (en < 0) { const char* e = getenv("RFOM_COOP_ML"); en = (e && atoi(e) == 0) ? 0 : 1; }
    if (!en || !player) { s_ml_owner = player; s_ml_owner_scored = 0; return 1; }
    const ULONGLONG now = GetTickCount64();
    int me = -1, old = 0, active = 0;
    for (int i = 0; i < 4; i++) {
        if (s_mlp[i].obj == player) me = i;
        if (s_mlp[i].seen < s_mlp[old].seen) old = i;
    }
    if (me < 0) { me = old; s_mlp[me].obj = player; s_mlp[me].score = 0; }
    s_mlp[me].seen = now;
    for (int i = 0; i < 4; i++) if (s_mlp[i].obj && now - s_mlp[i].seen < 1000) active++;
    if (active <= 1) { s_ml_owner = player; s_ml_owner_scored = 0; return 1; }
    const int fed = g_ml_fed_rx || g_ml_fed_ry;
    const int mv = fabsf(rp) > 0.02f || fabsf(ry) > 0.02f;
    int sc = s_mlp[me].score;
    if (fed && mv) sc += 1; else if (!fed && mv) sc -= 2;
    s_mlp[me].score = sc > 60 ? 60 : sc < -60 ? -60 : sc;
    int best = -1;
    for (int i = 0; i < 4; i++)
        if (s_mlp[i].obj && now - s_mlp[i].seen < 1000 && s_mlp[i].score >= 3 && (best < 0 || s_mlp[i].score > s_mlp[best].score)) best = i;
    const uint32_t ow = best >= 0 ? s_mlp[best].obj : 0u;
    if (ow != s_ml_owner) { static int n = 0;
        if (n++ < 20) fprintf(stderr, "[mouselook] split screen: %d players, mouse look %s 0x%08X%c", active, ow ? "drives" : "off (stick) until it follows", ow ? ow : player, 10); }
    s_ml_owner = ow;
    s_ml_owner_scored = 1;
    return player == ow;
}
/* Issue #26: aim assist on/off. Byte +0x74 of a player's controller options
 * block ([[player+0x3E90]+0x1AC0], the 0x78-byte per-controller entries that
 * func_002B3358 sets up with +0x74 = 1; no game menu shows it, but it is part
 * of the settings block the save keeps) switches the game's aim assist for that player:
 *   func_002A4D14 (look code) at 0x2A5044 only takes the assist path when it
 *     is set: the view slows down over a target (factors f28/f30) and is pulled
 *     toward it (f26/f29), both applied to the look rates at 0x2A5060;
 *   func_002AB0A8 at 0x2AB208: tracking of that target while strafing;
 *   func_0029ADF8 (two checks from 0x29B068): the stick response used with it.
 * Enemies never read it (it is the human players' controller block).
 * PORT_AIM_ASSIST (RFOM_AIM_ASSIST also works; PORT_ wins): unset / auto = off
 * for the keyboard & mouse player, on for a controller; on / 1 = on (as on PS3);
 * off / 0 = off for every player. The F9 menu's "Aim assist" row changes it
 * live (rfom_aim_assist_set, rfom_pcextra.cpp). It is set back to 1 as soon as
 * assist should be on again (RFOM_AIM_ASSIST_RESTORE, see aim_assist_apply). */
extern "C" volatile int g_rfom_input_kbm;   /* cellPad.c: port 0 is the keyboard */
static volatile int s_aa_mode = -2;   /* -2 not read yet, -1 auto, 0 off, 1 on */
static int s_seq_aa_was = -1;   /* RFOM_SCRIPT_TURN_FIX: options byte +0x74 when the last recorded walk began */
static int aim_assist_parse(const char* e)
{
    if (!e || !*e || !_stricmp(e, "auto")) return -1;
    if (!_stricmp(e, "on")) return 1;
    if (!_stricmp(e, "off")) return 0;
    return atoi(e) != 0 ? 1 : 0;
}
static void aim_assist_log(int m)
{
    fprintf(stderr, "[aimassist] aim assist: %s%c", m < 0 ? "auto (off with keyboard & mouse, on with a controller)"
                                                : m ? "on (as on PS3)" : "off", 10);
}
/* Start-up value, once: PORT_AIM_ASSIST, else RFOM_AIM_ASSIST, else auto. PORT_AIM_ASSIST is
   rewritten to the normalised value ("on" / "off", removed for auto) so the F9 row, which
   reads PORT_AIM_ASSIST, shows the mode really in use (alias, "1" / "0"). */
extern "C" void rfom_aim_assist_init(void)
{
    static volatile LONG once = 0;
    if (InterlockedCompareExchange(&once, 1, 0) != 0) return;
    const char* v = getenv("PORT_AIM_ASSIST");
    if (!v || !*v) v = getenv("RFOM_AIM_ASSIST");
    const int m = aim_assist_parse(v);
    _putenv_s("PORT_AIM_ASSIST", m < 0 ? "" : m ? "on" : "off");
    if (s_aa_mode == -2) { aim_assist_log(m); s_aa_mode = m; }
}
/* live change (F9 row): "" = auto, "on", "off" */
extern "C" void rfom_aim_assist_set(const char* v)
{
    rfom_aim_assist_init();
    const int m = aim_assist_parse(v);
    if (m != s_aa_mode) aim_assist_log(m);
    s_aa_mode = m;
}
static void aim_assist_apply(uint32_t player)
{
    if (s_aa_mode == -2) rfom_aim_assist_init();
    const int mode = s_aa_mode;
    if (!player || player >= 0xF0000000u) return;
    const uint32_t ctrl = vm_read32(player + 0x3E90);
    if (!ctrl || ctrl >= 0xF0000000u) return;
    const uint32_t opts = vm_read32(ctrl + 0x1AC0);
    if (!opts || opts >= 0xF0000000u) return;
    /* RFOM_SCRIPT_TURN_FIX: the recorded walks (sequence state 1, player word
     * +0x3F04) replay a pad recorded with this byte on. The on-foot turn code
     * (func_0029ADF8, state 0 at 0x29B068 / 0x29B10C) picks its look-rate curve
     * from it, also while a sequence plays (it only pins the sensitivity to 1.0
     * then): on = 50..150 deg/s yaw, 0 = 50..360. With it off (auto with
     * keyboard & mouse, or off in the options) every recorded turn came out up
     * to 2.4x too far and Hale walked into walls (Bracknell). Held on while the
     * recording plays, then put back. RFOM_SCRIPT_TURN_FIX=0 = as before. */
    {
        static int en = -1;
        if (en < 0) { const char* e = getenv("RFOM_SCRIPT_TURN_FIX"); en = (e && atoi(e) == 0) ? 0 : 1; }
        static struct { uint32_t ea; uint8_t v; } held[4];
        int k = 0;
        while (k < 4 && held[k].ea != opts) k++;
        if (en && vm_read32(player + 0x3F04) == 1) {
            const uint8_t cur = vm_read8(opts + 0x74);
            if (k == 4) {
                for (k = 0; k < 4 && held[k].ea; k++) {}
                if (k == 4) k = 0;
                held[k].ea = opts; held[k].v = cur;
                s_seq_aa_was = cur;
            }
            if (!cur) vm_write8(opts + 0x74, 1);
            return;
        }
        if (k < 4) { vm_write8(opts + 0x74, held[k].v); held[k].ea = 0; }
    }
    int off = mode != 1;
    if (mode < 0) {
        const int kbm = g_rfom_input_kbm != 0 || GetTickCount64() - g_ml_kbm_ms < 500;
        /* split screen: only the mouse player's controller (unknown yet = leave it).
           g_rfom_opts_ea is only set with direct mouse look on; with mouse_look = stick
           the owner ml_coop_owner picked (it runs either way) tells which player it is. */
        int mine = !g_rfom_split;
        if (g_rfom_opts_ea) mine = opts == g_rfom_opts_ea;
        else if (g_rfom_split && s_ml_owner_scored && s_ml_owner && s_ml_owner < 0xF0000000u) {
            const uint32_t oc = vm_read32(s_ml_owner + 0x3E90);
            mine = oc && oc < 0xF0000000u && vm_read32(oc + 0x1AC0) == opts;
        }
        off = kbm && mine;
    }
    static struct { uint32_t ea; uint8_t v; } saved[8];
    int i = 0;
    while (i < 8 && saved[i].ea != opts) i++;
    const uint8_t cur = vm_read8(opts + 0x74);
    if (off) {
        if (i == 8) {
            for (i = 0; i < 8 && saved[i].ea; i++) {}
            if (i == 8) i = 0;
            saved[i].ea = opts; saved[i].v = cur;
            static int n = 0;
            if (n++ < 40) fprintf(stderr, "[aimassist] off for player 0x%08X (options 0x%08X, was %u)%c", player, opts, cur, 10);
        }
        if (cur) vm_write8(opts + 0x74, 0);
    } else {
        /* RFOM_AIM_ASSIST_RESTORE: the options entries are part of the 0x3378-byte
         * settings block the game saves (func_0004E72C / func_0004F298 copy it out,
         * func_00050060 loads it back at 0x501D4) and only func_002B3358 (defaults)
         * ever sets +0x74, always to 1. So a 0 here is the port's own "off" that got
         * saved with a checkpoint; putting back that saved 0 left aim assist off for
         * good, also with a controller or with "on". On = 1, as on PS3. */
        static int fix = -1;
        if (fix < 0) { const char* e = getenv("RFOM_AIM_ASSIST_RESTORE"); fix = (e && atoi(e) == 0) ? 0 : 1; }
        if (i < 8) {
            vm_write8(opts + 0x74, fix ? 1 : saved[i].v);
            static int n = 0;
            if (n++ < 40) fprintf(stderr, "[aimassist] back on for player 0x%08X%c", player, 10);
            saved[i].ea = 0;
        } else if (fix && !cur) {
            vm_write8(opts + 0x74, 1);
        }
    }
}
extern "C" void rfom_cheats_player(uint32_t player);   /* rfom_cheats.cpp */
/* RFOM_KBM_DUAL_PISTOL_RMB (cellPad.c): note while the keyboard player holds
 * the Reapers. The held weapon is the moby behind the handle at [hero+0x600]
 * (func_002964B8: index = low 16 bits into the moby array [[0x67C340]] of
 * 0x180-byte mobys, valid while moby+0x64 == handle). Its class (moby+0x52)
 * 0x784 / 0x788 is weapon type 11 in func_002660D8 -- the class of the York
 * "2A_DualPistols_SecondPlaythrough" pickup (level20). */
extern "C" volatile unsigned long long g_rfom_dualpistol_ms;
static void dualpistol_watch(uint32_t hero)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_KBM_DUAL_PISTOL_RMB"); en = (e && atoi(e) == 0) ? 0 : 1; }
    if (!en || !hero || hero >= 0xF0000000u) return;
    const uint32_t ctrl = vm_read32(hero + 0x3E90);
    if (!ctrl || ctrl >= 0xF0000000u) return;
    if (g_rfom_split) {   /* split screen: the mouse player only (owner test as aim_assist_apply; unknown = skip) */
        const uint32_t opts = vm_read32(ctrl + 0x1AC0);
        if (!opts || opts >= 0xF0000000u) return;
        if (g_rfom_opts_ea) { if (opts != g_rfom_opts_ea) return; }
        else {
            if (!s_ml_owner_scored || !s_ml_owner || s_ml_owner >= 0xF0000000u) return;
            const uint32_t oc = vm_read32(s_ml_owner + 0x3E90);
            if (!oc || oc >= 0xF0000000u || vm_read32(oc + 0x1AC0) != opts) return;
        }
    }
    /* The equipped weapon is [hero+0x600] (the equip routine func_002984F8
     * stores weapon moby+0x64 there); +0x608 is a temporary handle the game
     * clears, so reading it alone never saw the Reapers (Alex 2026-12-05).
     * RFOM_KBM_DUAL_PISTOL_SLOT=0 = the old +0x608-only read. */
    static int slot = -1;
    if (slot < 0) { const char* e = getenv("RFOM_KBM_DUAL_PISTOL_SLOT"); slot = (e && atoi(e) == 0) ? 0 : 1; }
    const uint32_t tbl = vm_read32(0x0067C340u);
    if (!tbl || tbl >= 0xF0000000u) return;
    const uint32_t base = vm_read32(tbl), cnt = vm_read32(tbl + 0x10);
    if (!base || base >= 0xF0000000u) return;
    for (int k = slot ? 0 : 1; k < 2; k++) {
        const uint32_t h = vm_read32(hero + (k ? 0x608u : 0x600u)), idx = h & 0xFFFFu;
        if (!h || idx > cnt) continue;
        const uint32_t moby = base + idx * 0x180u;
        if (vm_read32(moby + 0x64) != h) continue;
        const uint32_t cls = vm_read16(moby + 0x52);
        if (cls == 0x784u || cls == 0x788u) { g_rfom_dualpistol_ms = GetTickCount64(); return; }
    }
}
/* Remaster: weapon number keys (cellPad.c WEAPON1..9 / RFOM_WEAPON_KEYS).
 * The hero carries up to 16 weapons as moby handles at +0x628 + 4*i
 * (func_00296B0C); the game's next-weapon routine (func_0029DD68) walks those
 * slots in order and asks for one through func_00291CC8, which only stores the
 * weapon's handle (moby+0x64) at hero+0x3F68. func_00298B98 then equips it on
 * the game thread with the game's own checks (not mid-reload / mid-throw: it
 * keeps the request until they pass). So key N = the Nth filled slot,
 * requested the same way. Split screen: the keyboard / mouse player only. */
extern "C" volatile long g_rfom_weapon_req;
static void weapon_key_apply(uint32_t hero)
{
    if (!hero || hero >= 0xF0000000u) return;
    { static int test = -1; if (test < 0) { const char* e = getenv("RFOM_WEAPON_KEYS_TEST"); test = e ? atoi(e) : 0; }
      if (test) {   /* diagnostic: request slot 1, 2, 3, ... (2: 1, 2, last, last) every 4 s and log what is in hand */
          static int first = 1;
          if (first) { first = 0; fprintf(stderr, "[weaponkey] test: hero %08X, in hand %08X, slots %08X %08X %08X\n", hero,
                                          vm_read32(hero + 0x600u), vm_read32(hero + 0x628u), vm_read32(hero + 0x62Cu), vm_read32(hero + 0x630u)); }
          static ULONGLONG t0 = 0; static long nx = 0; static uint32_t held = 0;
          const ULONGLONG t = GetTickCount64();
          const uint32_t w = vm_read32(hero + 0x600u);
          if (w != held) { fprintf(stderr, "[weaponkey] test: in hand %08X -> %08X\n", held, w); held = w; }
          if (!t0) t0 = t;
          if (t - t0 > 4000) { t0 = t; static const long seq2[4] = { 1, 2, 10, 10 };   /* 2: WEAPON_LAST after 1, 2 */
              nx = test == 2 ? nx + 1 : nx % 3 + 1; InterlockedExchange(&g_rfom_weapon_req, test == 2 ? seq2[(nx - 1) & 3] : nx); }
      } }
    /* WEAPON_LAST: per hero, the weapon held before the one in hand (a 0 in between, e.g. on a ladder, is not a weapon) */
    static uint32_t s_wl_hero[4], s_wl_cur[4], s_wl_prev[4];
    int wl = 0;
    for (; wl < 4 && s_wl_hero[wl] != hero; wl++) {}
    if (wl == 4) { for (wl = 0; wl < 4 && s_wl_hero[wl]; wl++) {} if (wl == 4) wl = 0;
                   s_wl_hero[wl] = hero; s_wl_cur[wl] = s_wl_prev[wl] = 0; }
    { const uint32_t w = vm_read32(hero + 0x600u);
      if (w && w != s_wl_cur[wl]) { if (s_wl_cur[wl]) s_wl_prev[wl] = s_wl_cur[wl]; s_wl_cur[wl] = w; } }
    if (!g_rfom_weapon_req) return;
    if (g_rfom_split) {
        if (!s_ml_owner_scored || s_ml_owner != hero) return;
    }
    const long n = InterlockedExchange(&g_rfom_weapon_req, 0);
    if (n < 1 || n > 10) return;
    const uint32_t tbl = vm_read32(0x0067C340u);
    if (!tbl || tbl >= 0xF0000000u) return;
    const uint32_t base = vm_read32(tbl), cnt = vm_read32(tbl + 0x10);
    if (!base || base >= 0xF0000000u) return;
    int k = 0;
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t h = vm_read32(hero + 0x628u + 4u * i), idx = h & 0xFFFFu;
        if (!h || idx > cnt) continue;
        const uint32_t moby = base + idx * 0x180u;
        if (vm_read32(moby + 0x64) != h) continue;
        if (n == 10 ? h != s_wl_prev[wl] : ++k != n) continue;   /* 10: the previous weapon, if still carried */
        static int logs = 0;
        if (vm_read32(hero + 0x600u) == h) {
            if (logs++ < 20) fprintf(stderr, "[weaponkey] %ld: slot %u (class 0x%X) is already in hand\n", n, i, vm_read16(moby + 0x52));
            return;
        }
        vm_write32(hero + 0x3F68u, h);
        if (logs++ < 20) fprintf(stderr, "[weaponkey] %ld: slot %u, class 0x%X, handle %08X requested\n", n, i, vm_read16(moby + 0x52), h);
        return;
    }
    static int none = 0;
    if (none++ < 10) {
        if (n == 10) fprintf(stderr, "[weaponkey] last weapon: none to go back to (handle %08X not carried)\n", s_wl_prev[wl]);
        else fprintf(stderr, "[weaponkey] %ld: the hero carries only %d weapon(s)\n", n, k);
    }
}
/* #47 RFOM_CATHEDRAL_ASSIST (default 1; 0 = off): softlock safety net, not a
 * PS3 behaviour. Grimsby Cathedral (level41): script #29 reveals 30 Leapers
 * (group 0x36, "Swarmer Follow Path") in batches gated by Is Dead(group 0x36)
 * >= 5/10/15/21/25, and script #27 ("break_boards_intro") only sends the
 * two Steelheads (group 3) through the boards once Is Dead(group 0x36) >= 85%. A Leaper
 * that never reaches the player (stuck on geometry, off its path) keeps every
 * later gate shut and the wave never comes (GitHub #47). The path-node logic
 * (func_004FD9D0) is frame-rate independent (half-plane passing test), so no
 * timing root cause was found. Hooked into Is Dead's group loop (func_00249658,
 * tools/hooks/game.json): on level41, for group 0x36 only, a living member
 * also counts as dead once it has been seen moving (so a hidden, not yet
 * revealed Leaper never counts), then stayed within 1.5 m of one spot for more
 * than 20 s of play, is out of reach of every player (more than 25 m away, or
 * more than 4 m above the feet: rafters / ledges) and outside a 75-degree cone around each player's view direction (look angles
 * +0x360 / +0x364). Tracking is kept per handle and forgotten on a level change.
 * RFOM_CATHEDRAL_ASSIST=2 also logs a view direction that cannot be read. The Leaper itself is not touched. */
static uint32_t s_cath_pl[4];
static ULONGLONG s_cath_pl_t[4];
static void cath_note_player(uint32_t player)
{
    if (!player || player >= 0xF0000000u) return;
    const ULONGLONG now = GetTickCount64();
    int k = 0, old = 0;
    for (; k < 4; k++) { if (s_cath_pl[k] == player) break; if (s_cath_pl_t[k] < s_cath_pl_t[old]) old = k; }
    if (k == 4) k = old;
    s_cath_pl[k] = player; s_cath_pl_t[k] = now;
}
static bool cath_vec(uint32_t a, float v[3])
{
    for (int i = 0; i < 3; i++) { v[i] = ml_rdf(a + 4u * (uint32_t)i); if (!(fabsf(v[i]) < 1e5f)) return false; }
    return true;
}
extern "C" int rfx_level_gen(void);   /* rfom_pcextra.cpp */
extern "C" int rfom_cath_dead(uint32_t node, uint32_t list, uint32_t idx, uint32_t table)
{
    /* 1 = on, 2 = on + log a facing that cannot be read (once), 0 = off */
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_CATHEDRAL_ASSIST"); en = e ? atoi(e) : 1; }
    if (en <= 0 || !list || !table) return 0;
    if (vm_read32(node + 0x40) != 1 || (vm_read32(node + 0x44) & 0xFFFFu) != 0x36u) return 0;
    const ULONGLONG now = GetTickCount64();
    static ULONGLONG lvl_chk = 0; static int lvl41 = 0;
    if (now - lvl_chk > 2000) { lvl_chk = now; char lv[32]; rfx_level_name(lv, (int)sizeof lv); lvl41 = strcmp(lv, "level41") == 0; }
    if (!lvl41) return 0;
    const uint32_t h = vm_read32(list + 4u * idx);
    if ((h & 0xFFFFu) > vm_read32(table + 0x10)) return 0;
    const uint32_t ent = vm_read32(table) + (h & 0xFFFFu) * 0x180u;
    if (vm_read32(ent + 0x64) != h) return 0;
    /* position = the 0x180-byte moby record's own +0x30 (Follow Path func_004FD9D0 and func_001F8898
     * read it there; [record+0x40] is the creature object, speed at +0xA24) */
    float p[3];
    if (!cath_vec(ent + 0x30, p)) return 0;
    struct Mob { uint32_t h; float first[3], anchor[3]; ULONGLONG still_ms, seen_ms; int moved, said; };
    static Mob s_mob[64]; static int s_nmob = 0;
    /* Keyed by the handle, whose upper bits are the spawn generation, so a respawned Leaper in the
     * same record never inherits an old one's state. The play clock only runs across checks less
     * than 1 s apart (pause menu, alt-tab, loads and hitches freeze it; the state is kept). A level
     * change forgets everything. */
    static ULONGLONG last = 0, play = 0; static int gen = -1;
    const int g = rfx_level_gen();
    if (g != gen) { gen = g; s_nmob = 0; }
    else if (last && now - last < 1000) play += now - last;
    last = now;
    Mob* m = nullptr;
    for (int i = 0; i < s_nmob; i++) if (s_mob[i].h == h) { m = &s_mob[i]; break; }
    if (!m) {
        if (s_nmob < 64) m = &s_mob[s_nmob++];
        else {   /* full: reuse the entry not seen for longest (a dead Leaper: only living members are checked) */
            m = &s_mob[0];
            for (int i = 1; i < 64; i++) if (s_mob[i].seen_ms < m->seen_ms) m = &s_mob[i];
        }
        m->h = h; memcpy(m->first, p, sizeof p); memcpy(m->anchor, p, sizeof p); m->still_ms = play; m->moved = 0; m->said = 0;
    }
    m->seen_ms = now;
    auto d2 = [](const float* a, const float* b) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return x * x + y * y + z * z; };
    if (!m->moved && d2(p, m->first) > 2.0f * 2.0f) m->moved = 1;
    if (d2(p, m->anchor) > 1.5f * 1.5f) { memcpy(m->anchor, p, sizeof p); m->still_ms = play; }
    if (!m->moved || play - m->still_ms < 20000) return 0;
    int players = 0;
    for (int k = 0; k < 4; k++) {
        const uint32_t pl = s_cath_pl[k];
        if (!pl || now - s_cath_pl_t[k] > 2000) continue;
        /* +0x3E80/84/88 feet (x, height, z; fall_watch), +0x340/44/48 eye (the translation row of the
         * view matrix at +0x310) */
        float b[3], e[3];
        if (!cath_vec(pl + 0x3E80, b) || !cath_vec(pl + 0x340, e)) return 0;
        /* out of reach: more than 25 m from the feet and the eye, or (rafters / ledges) more than 4 m above the feet */
        const bool high = p[1] - b[1] > 4.0f;
        if (!high && (d2(p, b) <= 25.0f * 25.0f || d2(p, e) <= 25.0f * 25.0f)) return 0;
        /* view direction from the look angles: pitch +0x360, yaw +0x364 (func_002A4D14 integrates them,
         * func_000C2660 builds the view matrix at +0x310 from them; its third row, the facing that the
         * player setup turns back into yaw = atan2(x, z) and pitch = -atan2(y, horizontal), is
         * (sin yaw cos pitch, -sin pitch, cos yaw cos pitch)) */
        const float pitch = ml_rdf(pl + 0x360), yaw = ml_rdf(pl + 0x364);
        if (!(fabsf(pitch) < 2.0f) || !(fabsf(yaw) < 1000.0f)) {
            if (en >= 2) { static int said = 0; if (!said) { said = 1;
                fprintf(stderr, "[cathedral-assist] player %08X look angles unreadable (pitch %g yaw %g): Leapers treated as in view\n",
                        pl, (double)pitch, (double)yaw); } }
            return 0;   /* facing unknown: treat as in view */
        }
        const float f[3] = { sinf(yaw) * cosf(pitch), -sinf(pitch), cosf(yaw) * cosf(pitch) };
        const float v[3] = { p[0] - e[0], p[1] - e[1], p[2] - e[2] };
        const float vl = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!(vl > 0.0f) || (v[0] * f[0] + v[1] * f[1] + v[2] * f[2]) / vl > 0.26f) return 0;   /* within ~75 deg of the view */
        players++;
    }
    if (!players) return 0;
    /* one line per assist event (the first time this Leaper is counted) */
    if (!m->said) {
        m->said = 1;
        static int n = 0;
        if (n++ < 64)
            fprintf(stderr, "[cathedral-assist] Leaper %08X stuck at %.1f %.1f %.1f for %llu s, out of reach and view: counted as dead for the wave gate (RFOM_CATHEDRAL_ASSIST=0 = off)\n",
                    h, (double)p[0], (double)p[1], (double)p[2], (unsigned long long)((play - m->still_ms) / 1000));
    }
    return 1;
}

extern "C" volatile unsigned long long g_port_play_ms;   /* cellPad.c: PAD_ADAPTIVE_TRIGGERS */
#ifdef R1_CE_CONTROL_IMAGES
#include "tests/native_ce/control_images.inc"
#endif
extern "C" void rfom_mouselook_pre(uint32_t player)
{
    g_port_play_ms = GetTickCount64();
#ifdef R1_CE_CONTROL_IMAGES
    r1_control_image(player, g_port_play_ms, s_rf_upd_ms);
#endif
    cath_note_player(player);   /* #47 RFOM_CATHEDRAL_ASSIST */
    fall_watch(player);   /* v168 */
    rfom_cheats_player(player);   /* local hero for the cheats; God mode top-up */
    dualpistol_watch(player);
    weapon_key_apply(player);
    aim_assist_apply(player);
    { const int en = rfom_script30_on();
      const int sc = en && player && vm_read8(player + 0x3F07) == 1;
      if (sc != g_rfom_scripted) { g_rfom_scripted = sc; static int n = 0;
          /* the game clock's step min / max (0x10330B44 / 48) and the turn-curve byte, as evidence */
          if (n++ < 40) fprintf(stderr, "[script] player sequence %s (game step min %.4f max %.4f, turn byte was %d)\n",
                                sc ? "started: 30 fps pacing" : "ended: full frame rate",
                                (double)ml_rdf(0x10330B44u), (double)ml_rdf(0x10330B48u), s_seq_aa_was);
          if (!sc) s_seq_aa_was = -1; } }
    g_rfom_space_start = 0;   /* v160v: in play */
    g_rfom_play_ms = GetTickCount64();   /* v162: in-game menu mode is off while this is fresh */
    { g_rfom_play_frames = g_rfom_play_frames + 1; }   /* cellPad.c zoom hold: frames in play */
    g_rfom_pause_ui = 0;
    /* v167 diag: Shift+F10 records the player object (first 16 KB, every frame,
     * 30 s) to logs\\player_trace.bin, to find where position / velocity live.
     * Record: u64 ms, u32 player ea, u32 0, then 16384 bytes big-endian as in memory. */
    { static int was = 0; static FILE* pf = NULL; static ULONGLONG t0 = 0; static unsigned nfr = 0;
      /* v169c: also a press made while this hook was not running (loading screen) */
      const int dn = InterlockedExchange(&s_ptrace_armed, 0) != 0;
      if (dn && !was && !pf && player) {
          pf = fopen("logs\\player_trace.bin", "wb"); t0 = GetTickCount64(); nfr = 0;
          fprintf(stderr, "[ptrace] recording the player object (0x%08X) for 30 s\n", player);
      }
      was = dn;
      if (pf) {
          const ULONGLONG t = GetTickCount64();
          if (!player || t - t0 > 30000) {
              fclose(pf); pf = NULL;
              fprintf(stderr, "[ptrace] done: %u frames -> logs\\player_trace.bin\n", nfr);
          } else {
              /* v169b: + the object at [player+16016] (16 KB more), every 2nd frame */
              static uint8_t buf[32768]; static unsigned odd = 0;
              if (!(++odd & 1)) goto ptrace_skip;
              { const uint32_t c = vm_read32(player + 16016);
                for (uint32_t i = 0; i < 32768; i += 4) {
                  const uint32_t w = i < 16384 ? vm_read32(player + i) : (c ? vm_read32(c + i - 16384) : 0u);
                  buf[i] = (uint8_t)(w >> 24); buf[i+1] = (uint8_t)(w >> 16); buf[i+2] = (uint8_t)(w >> 8); buf[i+3] = (uint8_t)w; }
                const uint64_t ms = t - t0; const uint32_t hdr[2] = { player, c };
                fwrite(&ms, 8, 1, pf); fwrite(hdr, 4, 2, pf); fwrite(buf, 1, sizeof buf, pf); }
              nfr++;
              ptrace_skip:;
          }
      } }
    /* v162f: gore level. Options word [[[r2-0x77D0]-0x8000]+0x934+0x354]: 2 = full gore (blood),
       1 = reduced (set at boot from the console's license area, sysparam 0x0122). Log it, and
       keep it at 2 (RFOM_GORE=0 leaves it alone). */
    { static int force = -100; if (force == -100) { const char* e = getenv("RFOM_GORE"); force = e ? atoi(e) : 1; }
      static ULONGLONG lg = 0; const ULONGLONG t = GetTickCount64();
      const uint32_t tb = vm_read32(0x006BD648u - 0x77D0u); const uint32_t base = tb ? vm_read32(tb - 0x8000u) : 0;
      if (base) {
          const uint32_t ea = base + 0x934u + 0x354u; const uint32_t g = vm_read32(ea);
          /* v163d: log on change (whole session) instead of the first 5 minutes */
          const uint32_t td0 = vm_read32(0x006BD648u - 0x7FA0u);
          /* v163f: the real difficulty, as the "Difficulty level" strat node reads it (func_00242B48):
             word [[[r2-0x78E4]-0x78F0]] (0 easy .. 3 superhuman presumably) */
          const uint32_t tdf = vm_read32(0x006BD648u - 0x78E4u);
          const uint32_t pdf = tdf ? vm_read32(tdf - 0x78F0u) : 0;
          const uint32_t diff = pdf ? vm_read32(pdf) : 0xFFFFFFFFu;
          const uint32_t key = g | ((diff & 0xFFu) << 8)
                             | ((td0 ? (vm_read32(vm_read32(td0 - 0x7FF8u) + 0xCu) & 0xFFu) : 0xFFu) << 16);
          static uint32_t lastkey = 0xFFFFFFFFu;
          if (key != lastkey) { lastkey = key; lg = t; static int n = 0;
              if (rfom_stats_log() && n++ < 200) { const uint32_t ta = vm_read32(0x006BD648u - 0x7DC0u); const uint32_t area = ta ? vm_read32(vm_read32(ta - 0x7FF0u)) : 0xFFFFFFFFu;
                  FILE* f = fopen("logs\\gore.txt", n == 1 ? "w" : "a");
                  /* v163c: difficulty as func_0001C7E0 reads it: [[r2-0x7FA0]-0x7FF8]+0xC (word, 0 = none),
                     byte [[r2-0x7FA0]-0x7FF4]+0xC (raw level; the func returns 2 for raw >= 2) */
                  const uint32_t td = vm_read32(0x006BD648u - 0x7FA0u);
                  const uint32_t dw = td ? vm_read32(vm_read32(td - 0x7FF8u) + 0xCu) : 0xFFFFFFFFu;
                  const uint32_t db = td ? vm_read8(vm_read32(td - 0x7FF4u) + 0xCu) : 0xFFu;
                  if (f) { fprintf(f, "t=%llu gore@0x%08X=%u area=%d%s word=%u mode=%u DIFFICULTY=%d (@0x%08X)\n", t, ea, g, (int)area,
                                   (force > 0 && g == 1) ? " -> 2" : (force < 0 && g == 2) ? " -> 1" : "", dw, db, (int)diff, pdf); fclose(f); } } }
          if (force > 0 && g == 1) vm_write32(ea, 2);
          else if (force < 0 && g == 2) vm_write32(ea, 1);   /* v163e: RFOM_GORE=-1 = reduced gore (A/B test) */
      } }
    /* v164: dynamic difficulty. func_000108C0 eases the damage scalar d (0x10040654) the longer you
       spend in a section and the more you die: penalty (0x10179DB0, only ever grows, capped at 3) is
       subtracted from the difficulty's base d, floored at its minimum (Hard: base 8.5, min 7.0, max 11).
       The timers persist through Continue, so a long-tested section stays at the floor. From d the
       game derives 0x10040644 = 1.5^x, 0x10040648/0x1004064C = 0.667^x, 0x10040650 = 2^x, x = (d-5)/5.
       Default keeps the original behaviour; RFOM_DYNDIFF=0 pins d to the selected difficulty's base. */
    { static int dyn = -1; if (dyn < 0) { const char* e = getenv("RFOM_DYNDIFF"); dyn = (e && atoi(e) == 0) ? 0 : 1; }   /* v164b: original behaviour by default; RFOM_DYNDIFF=0 pins d */
      const uint32_t diff = vm_read32(0x1033CB00u);
      if (!dyn && diff >= 1 && diff <= 4) {
          const float base = ml_rdf(0x1004052Cu + 56u * diff + 0xCu);   /* per-difficulty table, entry +0xC */
          const float d = ml_rdf(0x10040654u);
          if (base > 0.0f && base < 20.0f && (d != base || ml_rdf(0x10179DB0u) != 0.0f)) {
              const float x0 = (d - 5.0f) / 5.0f, x = (base - 5.0f) / 5.0f;
              const float m644 = ml_rdf(0x10040644u);
              ml_wrf(0x10179DB0u, 0.0f);
              ml_wrf(0x10040654u, base);
              ml_wrf(0x10040650u, powf(2.0f, x));
              ml_wrf(0x1004064Cu, powf(0.667f, x));
              ml_wrf(0x10040648u, powf(0.667f, x));
              ml_wrf(0x10040644u, m644 * powf(1.5f, x - x0));   /* keeps the co-op factor, if any */
              static int n = 0;
              if (n++ < 50) { FILE* f = fopen("logs\\dyndiff.txt", n == 1 ? "w" : "a");
                  if (f) { fprintf(f, "t=%llu diff=%u d %.3f -> %.3f\n", GetTickCount64(), diff, d, base); fclose(f); } }
          } } }
    { static rfom_split_state ss;   /* split-screen co-op: the renderer pauses DLSS / FSR (rsx_fsr.inc) */
      if (player) {
          const int on = rfom_split_update(&ss, player, GetTickCount64(), 1000u, 60000u);
          if (on != (int)g_rfom_split) {
              g_rfom_split = on; static int n = 0;
              if (n++ < 20) fprintf(stderr, "[coop] split screen %s%c", on ? "on: two local players in play" : "off: one player", 10);
          }
      } }
    const int ml_own = ml_coop_owner(player, ml_rdf(player + 976), ml_rdf(player + 980));
    if (!g_ml_mode || !player) return;
    ml_load();
    if (!ml_stick_is_mouse()) return;   /* controller / look keys: the stick turns the view as on PS3 */
    if (!ml_own) return;   /* split screen: another player's view, or the mouse player not known yet */
    { static int en = -1; if (en < 0) { const char* e = getenv("RFOM_SCRIPT_WALK_FIX"); en = e ? atoi(e) != 0 : 1; }
      if (en) {
          const ULONGLONG t = GetTickCount64();
          if (ml_player_locked(player)) { s_ml_lock_ms = t; return; }   /* #38: the script owns the view */
          if (t - s_ml_lock_ms < 500 || t < s_ml_script_until) goto ml_skip_check;   /* no axis auto-detect on script turns */
      } }
    ml_check(g_ml_fed_rx, ml_rdf(player + 980), &s_ml_sx, &s_ml_bad_x, "yaw");
    ml_check(g_ml_fed_ry, ml_rdf(player + 976), &s_ml_sy, &s_ml_bad_y, "pitch");
    ml_skip_check:
    /* v169: scripted sequences (a chapter's opening walk) turn the camera by
     * writing these look rates themselves while the player's input is locked.
     * Zeroing them froze the scripted camera (and the script, waiting for its
     * turn to finish, cut the walk short); the mouse, applied straight to the
     * view, fought it. A look rate with no stick deflection fed = the game is
     * turning the view: leave it, and drop mouse input until it stops. */
    { const float rp = ml_rdf(player + 976), ry = ml_rdf(player + 980);
      const int fed = (g_ml_fed_rx >= 16 || g_ml_fed_rx <= -16 || g_ml_fed_ry >= 16 || g_ml_fed_ry <= -16);
      if (!fed && (fabsf(rp) > 0.02f || fabsf(ry) > 0.02f)) {
          if (GetTickCount64() > s_ml_script_until) { static int n = 0; if (n++ < 20) fprintf(stderr, "[mouselook] scripted camera: mouse paused%c", 10); }
          s_ml_script_until = GetTickCount64() + 400;
          return;
      } }
    if (GetTickCount64() < s_ml_script_until || ml_player_locked(player)) return;   /* v176: also the lock flag */
    ml_wrf(player + 976, 0.0f);
    ml_wrf(player + 980, 0.0f);
}
/* cellPad.c (SDL3): gyro aiming with the controller, taken here like the
 * mouse so it is not limited to the stick's resolution. */
extern "C" int cellpad_gyro_take(double* yaw_deg, double* pitch_deg);
extern "C" void rfom_mouselook(uint32_t player)
{
    if (!g_ml_mode || !player) return;
    if (player != s_ml_owner) return;   /* split screen: not the mouse player's view (ml_coop_owner) */
    ml_load();
    { const uint32_t c = vm_read32(player + 16016);
      g_rfom_opts_ea = c ? vm_read32(c + 6848) : 0; }
    const ULONGLONG now = GetTickCount64();
    long dx = tank_mouse_owns(s_tank_obj) ? 0 : InterlockedExchange(&g_kbm_ml_dx, 0);   /* the tank turret takes X (rfom_tank_mouse_apply) */
    long dy = InterlockedExchange(&g_kbm_ml_dy, 0); if (g_kbm_wheel_look_off) dx = dy = 0;   /* PORT_KBM_WHEEL: the mouse picks a weapon */
    /* counts gathered while the look code was not running (menus, pause,
     * cutscenes, a vehicle) are dropped, not applied in one jump */
    if (now - s_ml_last > 150 || !g_kbm_capture || !ml_stick_is_mouse()) dx = dy = 0;
    if (now < s_ml_script_until) dx = dy = 0;   /* v169: scripted camera */
    if (g_rfom_scripted || ml_player_locked(player)) dx = dy = 0;   /* v176: input-locked sequence (player +0x3F07) */
    s_ml_last = now;
    double gyx = 0.0, gyy = 0.0;   /* gyro: camera degrees (+ = right / down) */
    if (!ml_stick_is_mouse() && cellpad_gyro_take(&gyx, &gyy) &&
        (now < s_ml_script_until || g_rfom_scripted || ml_player_locked(player))) gyx = gyy = 0.0;
    /* v150: the game's controller sensitivity (options 0-9, stored as
     * setting/9 at [[player+16016]+6848]+68) scales the mouse the way it
     * scales the stick's turn speed (func_0029ADF8: speed * (0.5 + s), i.e.
     * 0.5x at 0, 1x at the middle, 1.5x at 9). */
    double gs = 1.0, zm = 1.0;   /* zm: the zoom part alone (the gyro has its own sensitivity) */
    { const uint32_t c = vm_read32(player + 16016);
      const uint32_t o = c ? vm_read32(c + 6848) : 0;
      if (o) { float sv = ml_rdf(o + 68); if (sv == sv) { if (sv < 0) sv = 0; if (sv > 1) sv = 1; gs = 0.5 + sv; } } }
    /* v166: aiming down sights / scopes narrow the FOV; scale the mouse by the
     * same magnification (ratio of tan(fov/2), as displayed) so a mouse move
     * covers the same part of the screen zoomed or not. RFOM_ZOOM_SENS=0 off,
     * or a 0..2 strength (1 = matched). */
    { static double zs = -1.0; if (zs < 0.0) { const char* e = getenv("RFOM_ZOOM_SENS"); zs = e ? atof(e) : 1.0;
                                               if (zs < 0.0) zs = 0.0; if (zs > 2.0) zs = 2.0; }
      const double f = g_rfom_game_fov, d2r = 3.14159265358979323846 / 180.0;
      if (zs > 0.0 && f < 81.5 && f > 1.0) {
          const double fa = rfom_fov_adjust(f), fb = rfom_fov_adjust(82.0);
          const double r = tan(fa * 0.5 * d2r) / tan(fb * 0.5 * d2r);
          if (r > 0.0 && r < 1.0) { gs *= pow(r, zs); zm *= pow(r, zs); }
      } }
    /* RFOM_ADS_SENS=<0.1..3> (default 1): extra multiplier while zoomed / aiming
     * (on top of RFOM_ZOOM_SENS's matching). */
    { static double ads = -1.0; if (ads < 0.0) { const char* e = getenv("RFOM_ADS_SENS"); ads = e ? atof(e) : 1.0;
                                                 if (!(ads >= 0.1)) ads = 1.0; if (ads > 3.0) ads = 3.0; }
      if (ads != 1.0 && g_rfom_game_fov < 81.5 && g_rfom_game_fov > 1.0) { gs *= ads; zm *= ads; } }
    const double k = g_ml_deg_per_count * gs * (3.14159265358979323846 / 180.0);
    const double kg = zm * (3.14159265358979323846 / 180.0);
    if (dx || gyx != 0.0) {
        double y = (double)ml_rdf(player + 868) + (double)s_ml_sx * ((double)dx * k + gyx * kg);
        while (y > 3.14159265358979323846) y -= 6.28318530717958647692;
        while (y < -3.14159265358979323846) y += 6.28318530717958647692;
        ml_wrf(player + 868, (float)y);
    }
    if (g_ml_invert_y) dy = -dy;
    if (dy) ml_wrf(player + 864, (float)((double)ml_rdf(player + 864) + (double)s_ml_sy * (double)dy * k * g_ml_sens_y));
    if (gyy != 0.0) ml_wrf(player + 864, (float)((double)ml_rdf(player + 864) + (double)s_ml_sy * gyy * kg));
}
/* cellPad.c PAD_AIM_HOLD: the game is zoomed (scope / iron sights narrow the FOV it sets). */
extern "C" int rfom_is_zoomed(void)
{
    return g_rfom_game_fov < 81.5 && g_rfom_game_fov > 1.0;
}
/* cellPad.c PAD_AIM_HOLD: no zoom clicks while a scripted sequence has the player (input locked). */
extern "C" int rfom_zoom_hold_blocked(void)
{
    return g_rfom_scripted;
}
/* Resistance port (v152): on-screen button prompts for keyboard & mouse.
 * The game's text ("Press <glyph> to jump") marks buttons with private-use
 * characters U+0A09..U+0A26, drawn as PS3 button icons by the font. When a
 * text file is registered (game func_000B98F0 / front end func_000C7180, the
 * loader of IGHW section 0x2600) and no controller is plugged in, each glyph
 * is replaced in memory by a 3-character key name from controls.txt ("[E]",
 * "LMB", "Spc"...). 3 characters because a glyph is 3 bytes of UTF-8 and the
 * string tables point into the text by offset.
 * Action glyphs (U+0A1B..) mean an ACTION (they follow the controller layout
 * on PS3); keys are bound to actions in the launcher, so the prompt shows the
 * key bound to that action's default button. */
#include <xinput.h>
#include <cctype>
#pragma comment(lib, "xinput.lib")
static const struct { uint16_t cp; const char* pad; const char* fixed; const char* full; } s_glyph_map[] = {
    { 0x0A0A, "L2", 0 }, { 0x0A0B, "R2", 0 },                     /* vehicle brake/reverse, accelerate */
    { 0x0A12, 0, "Mov", "WASD" }, { 0x0A16, 0, "Mse", "Mouse" },                   /* left stick, right stick */
    { 0x0A17, "DPAD_UP", 0 }, { 0x0A18, "DPAD_DOWN", 0 }, { 0x0A19, "DPAD_LEFT", 0 }, { 0x0A1A, "DPAD_RIGHT", 0 },
    { 0x0A1B, "TRIANGLE", 0 }, { 0x0A1C, "R1", 0 }, { 0x0A1D, "L1", 0 }, { 0x0A1E, "R2", 0 },
    { 0x0A1F, "CIRCLE", 0 }, { 0x0A20, "CROSS", 0 }, { 0x0A21, "R3", 0 }, { 0x0A22, "L2", 0 },
    { 0x0A23, "SQUARE", 0 }, { 0x0A24, "DPAD_RIGHT", 0 }, { 0x0A25, "DPAD_UP", 0 },
};
/* Short (3-char) name: fallback when a string can't be relocated. */
static void key3(const char* k, char out[4])
{
    static const struct { const char* n; const char* s; } t[] = {
        {"MOUSE1","LMB"},{"MOUSE2","RMB"},{"MOUSE3","MMB"},{"MOUSE4","MB4"},{"MOUSE5","MB5"},
        {"WHEELUP","WhU"},{"WHEELDOWN","WhD"},{"SPACE","Spc"},{"SHIFT","Sft"},{"LSHIFT","Sft"},{"RSHIFT","Sft"},
        {"CTRL","Ctl"},{"LCTRL","Ctl"},{"RCTRL","Ctl"},{"ALT","Alt"},{"TAB","Tab"},{"ENTER","Ent"},{"ESC","Esc"},
        {"BACKSPACE","Bks"},{"UP","Up "},{"DOWN","Dn "},{"LEFT","Lt "},{"RIGHT","Rt "},{"CAPSLOCK","Cap"},
        {"INSERT","Ins"},{"DELETE","Del"},{"HOME","Hom"},{"END","End"},{"PGUP","PgU"},{"PGDN","PgD"},
        {"GRAVE","[`]"},{"MINUS","[-]"},{"EQUALS","[=]"},{"LBRACKET","[[]"},{"RBRACKET","[]]"},{"BACKSLASH","[\\]"},
        {"SEMICOLON","[;]"},{"APOSTROPHE","[']"},{"COMMA","[,]"},{"PERIOD","[.]"},{"SLASH","[/]"},
    };
    for (auto& e : t) if (!_stricmp(k, e.n)) { memcpy(out, e.s, 4); return; }
    if (strlen(k) == 1) { out[0] = '['; out[1] = (char)toupper((unsigned char)k[0]); out[2] = ']'; out[3] = 0; return; }
    if ((k[0] == 'F' || k[0] == 'f') && strlen(k) <= 3) { snprintf(out, 4, "%-3s", k); return; }
    if (!_strnicmp(k, "NUM", 3) && strlen(k) == 4) { out[0] = 'N'; out[1] = 'm'; out[2] = k[3]; out[3] = 0; return; }
    snprintf(out, 4, "%.3s", k);
}
/* Full name (v153): "[Space]", "[Left Shift]"... Mouse buttons stay LMB/RMB. */
static void keyfull(const char* k, char out[24])
{
    static const struct { const char* n; const char* s; } t[] = {
        {"MOUSE1","LMB"},{"MOUSE2","RMB"},{"MOUSE3","MMB"},{"MOUSE4","Mouse 4"},{"MOUSE5","Mouse 5"},
        {"WHEELUP","Wheel Up"},{"WHEELDOWN","Wheel Down"},
        {"SPACE","[Space]"},{"SHIFT","[Shift]"},{"LSHIFT","[Shift]"},{"RSHIFT","[Right Shift]"},
        {"CTRL","[Ctrl]"},{"LCTRL","[Ctrl]"},{"RCTRL","[Right Ctrl]"},{"ALT","[Alt]"},{"TAB","[Tab]"},
        {"ENTER","[Enter]"},{"ESC","[Esc]"},{"BACKSPACE","[Backspace]"},{"UP","[Up]"},{"DOWN","[Down]"},
        {"LEFT","[Left]"},{"RIGHT","[Right]"},{"CAPSLOCK","[Caps Lock]"},{"INSERT","[Insert]"},
        {"DELETE","[Delete]"},{"HOME","[Home]"},{"END","[End]"},{"PGUP","[Page Up]"},{"PGDN","[Page Down]"},
        {"GRAVE","[`]"},{"MINUS","[-]"},{"EQUALS","[=]"},{"LBRACKET","[[]"},{"RBRACKET","[]]"},{"BACKSLASH","[\\]"},
        {"SEMICOLON","[;]"},{"APOSTROPHE","[']"},{"COMMA","[,]"},{"PERIOD","[.]"},{"SLASH","[/]"},
    };
    for (auto& e : t) if (!_stricmp(k, e.n)) { snprintf(out, 24, "%s", e.s); return; }
    if (strlen(k) == 1) { snprintf(out, 24, "[%c]", toupper((unsigned char)k[0])); return; }
    if (!_strnicmp(k, "NUM", 3) && strlen(k) == 4) { snprintf(out, 24, "[Num %c]", k[3]); return; }
    snprintf(out, 24, "[%.20s]", k);
    for (char* c = out + 2; *c; c++) *c = (char)tolower((unsigned char)*c);   /* "[F1]" stays, "[PAUSE]" -> "[Pause]" */
}
static int pad_key_for(const char* pad, char out3[4], char outf[24])
{
    FILE* f = fopen("controls.txt", "r");
    if (!f) return 0;
    char line[256]; int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        if (char* h = strchr(line, '#')) *h = 0;
        char* eq = strchr(line, '='); if (!eq) continue;
        *eq = 0;
        char k[64], v[64];
        if (sscanf(line, " %63s", k) != 1 || sscanf(eq + 1, " %63s", v) != 1) continue;
        if (!_stricmp(v, pad)) { key3(k, out3); keyfull(k, outf); found = 1; }
    }
    fclose(f);
    return found;
}
extern "C" uint32_t ps3_hle_heap_alloc(uint32_t size);
static char s_rep3[0x30][4], s_repf[0x30][24]; static int s_have[0x30];
static int* s_havep = s_have;   /* the table glyph_at uses (keyboard or Xbox) */
/* v153: the action glyph (Triangle) is "use" in nearly every prompt; it shows
 * the INTERACT key, except in text about melee, which shows the melee key. */
static char s_melee3[4], s_meleef[24]; static int s_have_melee = 0;
static int glyph_at(const uint8_t* q)            /* index of a button glyph at q, or -1 */
{
    if (q[0] != 0xE0 || q[1] != 0xA8 || q[2] < 0x80 || q[2] > 0xBF) return -1;
    const int k = 0x0A00 + (q[2] - 0x80) - 0x0A09;
    return (k >= 0 && k < 0x30 && s_havep[k]) ? k : -1;
}
static inline uint32_t be32p(const uint8_t* q) { return (uint32_t)((q[0] << 24) | (q[1] << 16) | (q[2] << 8) | q[3]); }
/* v160v: while a level loads and shows "Press the START button", Space also
 * presses Start (cellPad.c); cleared as soon as the player's look code runs,
 * so in play Space is only jump and never pauses. */
extern "C" volatile int g_rfom_space_start;
/* Xbox names for the action glyphs: the same table as the keys (s_glyph_map),
 * each PS3 button spelled as the Xbox button that the XInput mapping
 * (libs/input/cellPad.c) puts on it: Cross = A, Circle = B, Square = X,
 * Triangle = Y, L1/R1 = LB/RB, L2/R2 = LT/RT, L3/R3 = LS/RS, Start = Menu,
 * Select = View. */
static char s_xrep3[0x30][4], s_xrepf[0x30][24]; static int s_xhave[0x30];
static void prompts_init_xbox(void)
{
    static const struct { const char* ps; const char* s3; const char* full; } x[] = {
        {"CROSS","(A)","[A]"},{"CIRCLE","(B)","[B]"},{"SQUARE","(X)","[X]"},{"TRIANGLE","(Y)","[Y]"},
        {"L1","LB ","[LB]"},{"R1","RB ","[RB]"},{"L2","LT ","[LT]"},{"R2","RT ","[RT]"},
        {"L3","LS ","[LS]"},{"R3","RS ","[RS]"},{"START","Mnu","[Menu]"},{"SELECT","Vw ","[View]"},
        {"DPAD_UP","DpU","[D-pad Up]"},{"DPAD_DOWN","DpD","[D-pad Down]"},
        {"DPAD_LEFT","DpL","[D-pad Left]"},{"DPAD_RIGHT","DpR","[D-pad Right]"},
    };
    for (auto& g : s_glyph_map) {
        const int i = g.cp - 0x0A00 - 0x09; if (i < 0 || i >= 0x30) continue;
        const char *s3 = nullptr, *full = nullptr;
        if (g.cp == 0x0A12) { s3 = "LS "; full = "Left Stick"; }
        else if (g.cp == 0x0A16) { s3 = "RS "; full = "Right Stick"; }
        else if (g.pad) for (auto& e : x) if (!strcmp(g.pad, e.ps)) { s3 = e.s3; full = e.full; break; }
        if (!s3) continue;
        memcpy(s_xrep3[i], s3, 4); snprintf(s_xrepf[i], 24, "%s", full); s_xhave[i] = 1;
    }
}
/* Nintendo names (ps3emu/port_pc_extras.h pcx_nx_label): by position, or by
 * label with PAD_NINTENDO_SWAP (cellpad_nintendo_swap); rebuilt when that changes. */
extern "C" int cellpad_nintendo_swap(void);   /* cellPad.c */
static char s_nrep3[0x30][4], s_nrepf[0x30][24]; static int s_nhave[0x30]; static int s_nswap_built = -1;
/* v191: the front end's own font codes for the online lobby's prompts (lobby
 * text: U+0A0C Triangle, 0A0D Start, 0A0E Select, 0A0F L1, 0A10 L2, 0A11 L3,
 * 0A13 R1, 0A14 R2, 0A15 R3; 0A0A is Square, see v185 below). Front end, online only. */
static const struct { uint16_t cp; const char* pad; int nx; const char* x3; const char* xf; } s_fe_lobby[] = {
    {0x0A0C,"TRIANGLE",3,"(Y)","[Y]"}, {0x0A0D,"START",5,"Mnu","[Menu]"}, {0x0A0E,"SELECT",4,"Vw ","[View]"},
    {0x0A0F,"L1",6,"LB ","[LB]"}, {0x0A10,"L2",7,"LT ","[LT]"}, {0x0A11,"L3",8,"LS ","[LS]"},
    {0x0A13,"R1",10,"RB ","[RB]"}, {0x0A14,"R2",11,"RT ","[RT]"}, {0x0A15,"R3",12,"RS ","[RS]"},
};
static int s_fe_online = 0;
static char s_sel_kb[40];   /* "[Tab] key": the Select key, for the lobby's "SELECT button" plate */
static void prompts_init_nintendo(void)
{
    const int sw = cellpad_nintendo_swap();
    if (sw == s_nswap_built) return;
    s_nswap_built = sw;
    static const struct { const char* ps; int idx; } x[] = {
        {"CIRCLE",0},{"SQUARE",1},{"CROSS",2},{"TRIANGLE",3},{"SELECT",4},{"START",5},
        {"L1",6},{"L2",7},{"L3",8},{"R1",10},{"R2",11},{"R3",12},
    };
    for (auto& g : s_glyph_map) {
        const int i = g.cp - 0x0A00 - 0x09; if (i < 0 || i >= 0x30) continue;
        const char* lab = nullptr;
        if (g.cp == 0x0A12) lab = "LS";
        else if (g.cp == 0x0A16) lab = "RS";
        else if (g.pad) {
            for (auto& e : x) if (!strcmp(g.pad, e.ps)) { lab = pcx_nx_label(e.idx, sw); break; }
            if (!lab && s_xhave[i]) { memcpy(s_nrep3[i], s_xrep3[i], 4); memcpy(s_nrepf[i], s_xrepf[i], 24); s_nhave[i] = 1; continue; }
        }
        if (!lab) continue;
        const int face = strlen(lab) == 1 && isalpha((unsigned char)lab[0]);
        if (face) snprintf(s_nrep3[i], 4, "(%s)", lab); else snprintf(s_nrep3[i], 4, "%-3.3s", lab);
        if (g.cp == 0x0A12) snprintf(s_nrepf[i], 24, "Left Stick");
        else if (g.cp == 0x0A16) snprintf(s_nrepf[i], 24, "Right Stick");
        else snprintf(s_nrepf[i], 24, "[%s]", lab);
        s_nhave[i] = 1;
    }
    if (s_fe_online) {   /* v191: the online lobby's glyphs (s_fe_lobby; 0A0A = Square there) */
        auto put = [sw](int i, int idx) {
            const char* lab = pcx_nx_label(idx, sw); if (!lab) return;
            const int face = strlen(lab) == 1 && isalpha((unsigned char)lab[0]);
            if (face) snprintf(s_nrep3[i], 4, "(%s)", lab); else snprintf(s_nrep3[i], 4, "%-3.3s", lab);
            snprintf(s_nrepf[i], 24, "[%s]", lab); s_nhave[i] = 1; };
        put(0x0A0A - 0x0A09, 1);
        for (auto& g : s_fe_lobby) put(g.cp - 0x0A09, g.nx);
    }
}
static void prompts_init(void)
{
    static int init = 0;
    prompts_init_nintendo();
    if (!init) { init = 1;
        prompts_init_xbox();
        s_nswap_built = -1; prompts_init_nintendo();
        for (auto& g : s_glyph_map) { const int i = g.cp - 0x0A00 - 0x09; if (i < 0 || i >= 0x30) continue;
            if (g.fixed) { memcpy(s_rep3[i], g.fixed, 4); snprintf(s_repf[i], 24, "%s", g.full); s_have[i] = 1; }
            else if (g.cp == 0x0A1B) {
                s_have_melee = pad_key_for("TRIANGLE", s_melee3, s_meleef);
                s_have[i] = pad_key_for("INTERACT", s_rep3[i], s_repf[i]);
                if (!s_have[i] && s_have_melee) { memcpy(s_rep3[i], s_melee3, 4); memcpy(s_repf[i], s_meleef, 24); s_have[i] = 1; }
                if (!s_have_melee) { memcpy(s_melee3, s_rep3[i], 4); memcpy(s_meleef, s_repf[i], 24); s_have_melee = s_have[i]; }
            }
            else s_have[i] = pad_key_for(g.pad, s_rep3[i], s_repf[i]); }
        /* v160: the front end is driven by the menu controls (cellPad.c):
         * left click selects, Esc goes back. */
        { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
          const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
          if (!_stricmp(b, "ResistanceFoM.exe")) {
              const int cx = 0x0A20 - 0x0A09, ci = 0x0A1F - 0x0A09;
              memcpy(s_rep3[cx], "Spc", 4); snprintf(s_repf[cx], 24, "[Space]"); s_have[cx] = 1;
              memcpy(s_rep3[ci], "Esc", 4); snprintf(s_repf[ci], 24, "[Esc]"); s_have[ci] = 1;
              /* v185: in the front end's lobby text U+0A0A is the SQUARE
               * button ("[sq] CREATE GAME", "[sq] VOTE TO START"; the lobby's
               * own art is named "SQ - CREATE GAME"), not L2 -- the prompts
               * read "[Shift]" and Shift did nothing. Name the Square key. */
              const int sq = 0x0A0A - 0x0A09;
              char k3[4], kf[24];
              if (getenv("PS3_NET_ONLINE")) {   /* the lobby is only reached online */
              if (pad_key_for("SQUARE", k3, kf)) { memcpy(s_rep3[sq], k3, 4); memcpy(s_repf[sq], kf, 24); s_have[sq] = 1; }
              memcpy(s_xrep3[sq], "(X)", 4); snprintf(s_xrepf[sq], 24, "[X]"); s_xhave[sq] = 1;
              /* v191: the lobby's other button glyphs ("[R2] TEXT CHAT", "[L1] / [L2]
               * SCROLL", "[Tri] OPTIONS", sort / filter / tab prompts) */
              for (auto& g : s_fe_lobby) { const int i = g.cp - 0x0A09;
                  if (pad_key_for(g.pad, k3, kf)) { memcpy(s_rep3[i], k3, 4); memcpy(s_repf[i], kf, 24); s_have[i] = 1; }
                  memcpy(s_xrep3[i], g.x3, 4); snprintf(s_xrepf[i], 24, "%s", g.xf); s_xhave[i] = 1; }
              s_fe_online = 1; s_nswap_built = -1; prompts_init_nintendo();
              if (pad_key_for("SELECT", k3, kf)) snprintf(s_sel_kb, sizeof s_sel_kb, kf[0] == '[' ? "%s key" : "%s", kf); }
          } } }
}
/* One text file as loaded (its original bytes) and as last patched, so the
 * prompts can be redone for another device while it stays loaded. */
struct PromptFile { uint32_t base, end, hash; int mode; std::vector<uint8_t> orig; uint32_t blk[4], blksz[4]; };
static std::vector<PromptFile> s_pfiles;
static std::mutex s_pfiles_mu;
static uint32_t prompt_hash(const uint8_t* q, uint32_t n)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) { h ^= q[i]; h *= 16777619u; }
    return h;
}
/* mode: 0 keyboard names, 1 Xbox names, 2 PlayStation (the game's own glyphs), 3 Nintendo names */
static void prompts_apply(uint32_t base, uint32_t end, int mode, uint32_t* blkp, uint32_t* blkszp, bool first)
{
    const uint32_t n = vm_read32(base + 8);
    const int keep = mode == 2;   /* PlayStation pad: the game's own button glyphs */
    if (mode == 3) prompts_init_nintendo();
    char (*rep3)[4] = mode == 1 ? s_xrep3 : mode == 3 ? s_nrep3 : s_rep3;
    char (*repf)[24] = mode == 1 ? s_xrepf : mode == 3 ? s_nrepf : s_repf;
    const char* meleef = mode == 1 ? s_xrepf[0x0A1B - 0x0A09] : mode == 3 ? s_nrepf[0x0A1B - 0x0A09] : s_meleef;
    s_havep = mode == 1 ? s_xhave : mode == 3 ? s_nhave : s_have;
    extern uint8_t* vm_base;
    uint8_t* p = vm_base + base;
    int moved = 0;
    /* 1. Full names (v153b): copy each string that has a button glyph, with the
     *    glyphs spelled out, into new guest memory, and repoint whatever refers
     *    to it. The reference is found by value: a 32-bit word equal to the
     *    string's offset (from the file or from one of its sections) that sits
     *    among other words pointing at string starts (a string table). The game
     *    adds it to the base in 32 bits, so a wrapped offset still lands on the copy. */
    static int full = -1;
    if (full < 0) { const char* e = getenv("RFOM_KEY_FULLNAMES"); full = e ? atoi(e) : 1; }
    uint32_t nrefs = 0;
    std::vector<uint32_t> starts;                           /* strings to rewrite */
    std::vector<const char*> isgrab;   /* replacement text, or 0 (v160n) */
    for (uint32_t i = 0; !keep && i + 2 < end; i++) {       /* strings with a glyph */
        if (glyph_at(p + i) < 0) continue;
        uint32_t st = i; while (st > 0 && p[st - 1] && i - st < 4096) st--;
        if (st == 0 || p[st - 1]) { i += 2; continue; }
        starts.push_back(st); isgrab.push_back(nullptr);
        while (i < end && p[i]) i++;
    }
    /* v154: the "shake both sticks to break free" text -> a mouse version */
    const char* const kGrabText = mode ? "Rapidly move both sticks to break a Chimeran grapple."
                                      : "Shake the mouse to break a Chimeran grapple.";
    static int grab_en = -1;
    if (grab_en < 0) { const char* e = getenv("RFOM_GRAB_PROMPT"); grab_en = e ? atoi(e) : 1; }
    /* v160n: front end: the button pictures next to BACK / SELECT are hidden
     * (rsx_d3d12_backend.c) and the words carry the key instead. */
    static int fe_menu = -1;
    if (fe_menu < 0) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
        const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp; const char* e = getenv("RSX_FE_KEYCAPS");
        fe_menu = (!_stricmp(b, "ResistanceFoM.exe") && e && atoi(e) == 3) ? 1 : 0; }   /* v160p: off -- menus use Anark scene strings */
    /* v160v: "Press the START button" (level intro card): on keyboard it's Space,
     * on an Xbox pad the Menu button, on a Nintendo pad + */
    for (uint32_t i = 1; mode != 2 && i < end; i++) {
        if (p[i - 1] != 0 || p[i] == 0) continue;
        uint32_t m = 0; while (i + m < end && p[i + m] && m < 64) m++;
        const char* r = nullptr;
        if (m == 22 && !memcmp(p + i, "Press the START button", 22)) r = mode == 3 ? "Press the + button" : mode ? "Press the MENU button" : "Press the SPACE bar";
        else if (m == 34 && !memcmp(p + i, "Press the START button to continue", 34)) r = mode == 3 ? "Press the + button to continue" : mode ? "Press the MENU button to continue" : "Press the SPACE bar to continue";
        else if (m == 35 && !memcmp(p + i, " Press the START button to continue", 35)) r = mode == 3 ? " Press the + button to continue" : mode ? " Press the MENU button to continue" : " Press the SPACE bar to continue";
        else if (m == 13 && s_fe_online && !memcmp(p + i, "SELECT button", 13))   /* v191: the lobby's BUDDY LIST plate */
            r = mode == 3 ? "- button" : mode ? "VIEW button" : s_sel_kb[0] ? s_sel_kb : nullptr;
        if (r) { size_t si = 0; while (si < starts.size() && starts[si] != i) si++;
                 if (si == starts.size()) { starts.push_back(i); isgrab.push_back(r); } else isgrab[si] = r; }
        i += m;
    }
    if (first) { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);   /* a level is loading: Space = Start until the player moves */
      { static int dn = 0; const char* e = getenv("RFOM_TEXT_DUMP");   /* diagnostic: the level text files as loaded */
        if (e && atoi(e) && dn < 8) { char fn[64]; snprintf(fn, sizeof fn, "logs\\text_%d.bin", dn++);
          if (FILE* f = fopen(fn, "wb")) { fwrite(p, 1, end, f); fclose(f); fprintf(stderr, "[text] dump %s (%u bytes)\n", fn, end); } } }
      const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
      /* v162b: not when the pause menu loads its text (play was running a moment ago) -- Space there is Cross */
      const ULONGLONG t = GetTickCount64();
      if (_stricmp(b, "ResistanceFoM.exe") && (!g_rfom_play_ms || t - g_rfom_play_ms > 3000)) g_rfom_space_start = 1;
      else if (_stricmp(b, "ResistanceFoM.exe")) g_rfom_pause_ui = 1; }   /* v162c: text loaded mid-play = the pause menu */
    for (uint32_t i = 1; fe_menu && mode == 0 && i < end; i++) {
        if (p[i - 1] != 0 || p[i] == 0) continue;
        uint32_t m = 0; while (i + m < end && p[i + m] && m < 64) m++;
        const char* r = nullptr;
        if (m == 4 && !memcmp(p + i, "BACK", 4)) r = "ESC  BACK";
        else if (m == 6 && !memcmp(p + i, "SELECT", 6)) r = "SPACE  SELECT";
        if (r) { starts.push_back(i); isgrab.push_back(r); }
        i += m;
    }
    for (uint32_t i = 1; grab_en && i < end; i++) {
        if (p[i - 1] != 0 || p[i] == 0) continue;
        uint32_t m = 0; while (i + m < end && p[i + m] && m < 1024) m++;
        if (m >= 12 && m < 1024) {
            std::string low; low.reserve(m); int lglyph = 0, rglyph = 0;
            for (uint32_t k = 0; k < m; k++) {
                const int g = (k + 2 < m) ? glyph_at(p + i + k) : -1;
                if (g == 0x0A12 - 0x0A09) lglyph = 1;
                if (g == 0x0A16 - 0x0A09) rglyph = 1;
                low += (char)tolower(p[i + k]);
            }
            (void)rglyph;
            const bool sticks = lglyph && low.find("grapple") != std::string::npos;
            const bool escape = true || low.find("free") != std::string::npos || low.find("grasp") != std::string::npos ||
                                low.find("escape") != std::string::npos || low.find("struggl") != std::string::npos ||
                                low.find("loose") != std::string::npos || low.find("grip") != std::string::npos ||
                                low.find("shake") != std::string::npos;
            if (sticks && escape) {
                size_t si = 0; while (si < starts.size() && starts[si] != i) si++;
                if (si == starts.size()) { starts.push_back(i); isgrab.push_back(kGrabText); } else isgrab[si] = kGrabText;
            }
        }
        i += m;
    }
    { static int logged_files = 0;                          /* what was found, for checking */
      if (first && !starts.empty() && rfom_stats_log() && logged_files++ < 12) {
        char pfn[MAX_PATH + 32]; { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
          const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp; snprintf(pfn, sizeof pfn, "logs\\prompts_%s.txt", b); }
        if (FILE* f = fopen(pfn, logged_files == 1 ? "w" : "a")) {
            fprintf(f, "== text file 0x%08X (%u bytes)\n", base, end);
            for (size_t si = 0; si < starts.size(); si++) {
                fprintf(f, "%s @0x%X: ", isgrab[si] ? "REPL  " : "prompt", starts[si]);
                for (uint32_t k = starts[si]; k < end && p[k]; k++) {
                    const int g = (k + 2 < end) ? glyph_at(p + k) : -1;
                    if (g >= 0) { fprintf(f, "{%04X}", 0x0A09 + g); k += 2; }
                    else fputc(p[k] >= 0x20 && p[k] < 0x7F ? p[k] : '?', f);
                }
                fputc('\n', f);
            }
            fclose(f); } } }
    std::vector<char> relocated(starts.size(), 0);
    if (full) {
        std::vector<uint32_t> rels(1, 0);
        rels.push_back(0u - base);       /* v155: the loader has already made the table entries absolute addresses */
        for (uint32_t i = 0; i < n; i++) { const uint32_t so = be32p(p + 0x10 + 16 * i + 4); if (so && so < end) rels.push_back(so); }
        auto plausible = [&](uint32_t v, uint32_t rel) -> bool {
            const uint32_t x = rel + v; return x > 0 && x < end && p[x - 1] == 0 && p[x] != 0; };
        std::unordered_multimap<uint32_t, uint32_t> words;  /* value -> position */
        words.reserve(end / 4);
        for (uint32_t i = 0x10; i + 4 <= end; i += 4) words.emplace(be32p(p + i), i);
        struct Ref { uint32_t pos, rel, si; };
        std::vector<Ref> refs;
        for (uint32_t si = 0; si < starts.size(); si++) {
            const uint32_t st = starts[si];
            for (uint32_t rel : rels) {
                if (rel > st && rel != 0u - base) continue;
                auto rg = words.equal_range(st - rel);
                for (auto it = rg.first; it != rg.second; ++it) {
                    const uint32_t i = it->second; int ok = 0;   /* at least two table neighbours */
                    for (uint32_t d = 4; d <= 16; d += 4)
                        ok += (i >= 0x10 + d && plausible(be32p(p + i - d), rel)) + (i + d + 4 <= end && plausible(be32p(p + i + d), rel));
                    if (ok >= 2) refs.push_back({ i, rel, si });
                }
            }
        }
        if (!refs.empty()) {
            std::string out; std::vector<uint32_t> at(starts.size(), 0xFFFFFFFFu);
            for (auto& r : refs) {
                if (at[r.si] != 0xFFFFFFFFu) continue;
                const uint32_t o = starts[r.si];
                size_t m = 0; for (; o + m < end && p[o + m]; m++) {}
                int melee = 0;
                for (size_t i = 0; i + 5 <= m && !melee; i++) melee = !_strnicmp((const char*)p + o + i, "melee", 5);
                at[r.si] = (uint32_t)out.size();
                if (isgrab[r.si]) { out += isgrab[r.si]; out += '\0'; continue; }
                for (size_t i = 0; i < m; i++) {
                    const int k = (i + 2 < m) ? glyph_at(p + o + i) : -1;
                    if (k == 0x0A1B - 0x0A09 && melee) { out += meleef; i += 2; }
                    else if (k >= 0) { out += repf[k]; i += 2; } else out += (char)p[o + i];
                }
                out += '\0';
            }
            uint32_t blk = blkp[mode];   /* one block per file and device, reused on every switch */
            if (!blk || blkszp[mode] < (uint32_t)out.size() + 16) {
                blk = ps3_hle_heap_alloc((uint32_t)out.size() + 16);
                blkp[mode] = blk; blkszp[mode] = blk ? (uint32_t)out.size() + 16 : 0;
            }
            if (blk) {
                memcpy(vm_base + blk, out.data(), out.size());
                for (auto& r : refs) vm_write32(base + r.pos, blk + at[r.si] - base - r.rel);
                nrefs = (uint32_t)refs.size();
                for (uint32_t si = 0; si < starts.size(); si++) if (at[si] != 0xFFFFFFFFu) { moved++; relocated[si] = 1; }
            }
        } else if (!starts.empty()) {                       /* layout not understood: keep a copy to look at */
            static int dumps = 0;
            if (dumps < 4) { char fn[64]; snprintf(fn, sizeof fn, "logs/textfile_%d.bin", dumps++);
                if (FILE* f = fopen(fn, "wb")) { fwrite(p, 1, end, f); fclose(f); } }
        }
    }
    /* 2. Anything left (no table found, or no memory): the grab text in place
     *    when it fits, and 3-character names for the glyphs. */
    for (size_t si = 0; si < starts.size(); si++) {
        if (!isgrab[si] || relocated[si]) continue;
        const uint32_t o = starts[si]; size_t m = 0; while (o + m < end && p[o + m]) m++;
        if (m >= strlen(isgrab[si])) { memcpy(p + o, isgrab[si], strlen(isgrab[si]) + 1); }
    }
    int done = 0;
    for (uint32_t i = 0; !keep && i + 2 < end; i++) {
        const int k = glyph_at(p + i);
        if (k < 0) continue;
        memcpy(p + i, rep3[k], 3); i += 2; done++;
    }
    static int logged = 0;
    if ((done || moved) && logged++ < 8)
        fprintf(stderr, "[prompts] text file 0x%08X (%s): %d string(s) with full names (%u reference(s)), %d icon(s) as short names%c",
                base, mode == 0 ? "keyboard" : mode == 3 ? "Nintendo" : "Xbox", moved, nrefs, done, 10);
}
extern "C" volatile int g_rfom_prompt_dev;
extern "C" volatile long g_rfom_prompt_gen;
extern "C" void (*volatile g_rfom_prompt_tick)(void);
/* Hot-swap (runs on the game thread, from cellPadGetData): when the device
 * used last changes, each text file still loaded and untouched since it was
 * patched gets its original bytes back and is patched for the new device. */
static void rfom_prompts_tick(void)
{
    static long seen = 0;
    const long gen = g_rfom_prompt_gen;
    if (gen == seen) return;
    std::lock_guard<std::mutex> lk(s_pfiles_mu);
    seen = gen;
    const int mode = g_rfom_prompt_dev;
    extern uint8_t* vm_base;
    int redone = 0;
    for (size_t i = 0; i < s_pfiles.size();) {
        PromptFile& f = s_pfiles[i];
        uint8_t* p = vm_base + f.base;
        if (vm_read32(f.base) != 0x49474857u || prompt_hash(p, f.end) != f.hash) {   /* unloaded / reused */
            s_pfiles.erase(s_pfiles.begin() + i); continue;
        }
        if (f.mode != mode) {
            memcpy(p, f.orig.data(), f.end);
            prompts_apply(f.base, f.end, mode, f.blk, f.blksz, false);
            f.mode = mode; f.hash = prompt_hash(p, f.end); redone++;
        }
        i++;
    }
    if (redone) fprintf(stderr, "[prompts] %d loaded text file(s) switched to %s prompts%c", redone,
                        mode == 0 ? "keyboard" : mode == 1 ? "Xbox" : mode == 3 ? "Nintendo" : "PlayStation", 10);
}
/* cellPadGetData (port 0) tick: the NVIDIA Reflex INPUT_SAMPLE marker and,
 * once a text file was patched, the prompt hot-swap above. */
extern "C" void rfom_reflex_input(void);   /* rfom_reflex.cpp */
static volatile int s_prompts_live = 0;
static void rfom_pad_tick(void)
{
#ifndef R1_NATIVE_CE_HOST
    rfom_reflex_input();
#endif
    if (s_prompts_live) rfom_prompts_tick();
}
extern "C" void rfom_pad_tick_install(void) { g_rfom_prompt_tick = rfom_pad_tick; }
/* PC port: console wording -> PC wording in every text file (all languages),
 * in place; see rfom_pctext.cpp (RFOM_PC_TEXT=0 turns it off). */
extern "C" int port_pc_text(uint8_t* p, uint32_t end);
extern "C" void rfom_text_patch(uint32_t file_obj)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_KEY_PROMPTS"); en = e ? atoi(e) : 1; }
    if (!file_obj) return;
    const uint32_t base = vm_read32(file_obj + 4);
    if (!base || vm_read32(base) != 0x49474857u) return;        /* "IGHW" */
    const uint32_t n = vm_read32(base + 8);
    if (n == 0 || n > 64) return;
    uint32_t end = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t off = vm_read32(base + 0x10 + 16 * i + 4), sz = vm_read32(base + 0x10 + 16 * i + 8) & 0xFFFFFFu;
        if (off + sz > end) end = off + sz;
    }
    if (!end || end > (16u << 20)) return;
    extern uint8_t* vm_base;
    {   /* before the prompts: their saved copy (f.orig) keeps the PC wording */
        std::lock_guard<std::mutex> lk(s_pfiles_mu);
        port_pc_text(vm_base + base, end);   /* idempotent */
    }
    if (!en) return;
    s_prompts_live = 1;
    if (g_rfom_prompt_tick != rfom_pad_tick) g_rfom_prompt_tick = rfom_pad_tick;
    prompts_init();
    std::lock_guard<std::mutex> lk(s_pfiles_mu);
    for (size_t i = 0; i < s_pfiles.size(); i++)
        if (s_pfiles[i].base == base) { s_pfiles.erase(s_pfiles.begin() + i); break; }
    PromptFile f; f.base = base; f.end = end; f.mode = g_rfom_prompt_dev;
    f.orig.assign(vm_base + base, vm_base + base + end);
    memset(f.blk, 0, sizeof f.blk); memset(f.blksz, 0, sizeof f.blksz);
    prompts_apply(base, end, f.mode, f.blk, f.blksz, true);
    f.hash = prompt_hash(vm_base + base, end);
    if (s_pfiles.size() >= 64) s_pfiles.erase(s_pfiles.begin());
    s_pfiles.push_back(std::move(f));
}
/* Resistance port (v153): separate melee and interact.
 * The game's "use" checks -- func_00296EBC (switches, doors, turrets...: claims
 * the player's use slot, then counts the button held/pressed) and func_00295FC8
 * (press-and-hold, e.g. leaving a vehicle) -- read the Action button (bit
 * 0x04000000 of the player's controller history slot, +0x54 held / +0x58 just
 * pressed, plus its time-since-pressed at ctrl+0x19A0+26*4, a press buffer). For the length of those
 * calls the bit is replaced by the INTERACT input (libs/input/cellPad.c), and
 * put back afterwards, so the melee code elsewhere still sees Triangle. */
extern "C" volatile int g_rfom_use_kbm, g_rfom_kbm_interact_bound, g_rfom_input_kbm;
extern "C" volatile uint16_t g_rfom_pad_btns0, g_rfom_pad_interact;
static thread_local int t_use_depth = 0;
static thread_local uint32_t t_use_slot = 0, t_use_ctrl = 0, t_use_s54, t_use_s58, t_use_hold;
static uint32_t s_use_last_slot = 0; static int s_use_held = 0, s_use_prev = 0;
static double s_use_since = 100.0; static LARGE_INTEGER s_use_t0;
extern "C" void rfom_use_begin(uint32_t player, uint32_t mask)
{
    if (t_use_depth++ || mask != 0x04000000u) return;
    t_use_slot = 0;
    static int en = -1;
    if (en < 0) { const char* e = getenv("RFOM_SPLIT_USE"); en = e ? atoi(e) : 1; }
    if (!en || !player) return;
    int held;
    if (g_rfom_input_kbm) { if (!g_rfom_kbm_interact_bound) return; held = g_rfom_use_kbm != 0; }
    else { if (!g_rfom_pad_interact) return; held = (g_rfom_pad_btns0 & g_rfom_pad_interact) != 0; }
    const uint32_t ctrl = vm_read32(player + 0x3E90);
    if (!ctrl || ctrl >= 0xF0000000u) return;
    if (g_rfom_opts_ea && vm_read32(ctrl + 0x1AC0) != g_rfom_opts_ea) return;   /* not the player's controller */
    const uint32_t idx = vm_read32(ctrl + 0x1AA4);
    if (idx >= 64) return;
    const uint32_t slot = ctrl + idx * 96;
    if (slot != s_use_last_slot) {                  /* a new game frame */
        LARGE_INTEGER now, f; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&f);
        const double dt = s_use_t0.QuadPart ? (double)(now.QuadPart - s_use_t0.QuadPart) / (double)f.QuadPart : 0.0;
        s_use_t0 = now;
        s_use_last_slot = slot; s_use_prev = s_use_held; s_use_held = held;
        s_use_since = (s_use_held && !s_use_prev) ? 0.0 : s_use_since + (dt > 0.1 ? 0.1 : dt);
    }
    const int pressed = s_use_held && !s_use_prev;
    t_use_slot = slot; t_use_ctrl = ctrl;
    t_use_s54 = vm_read32(slot + 0x54); t_use_s58 = vm_read32(slot + 0x58);
    t_use_hold = vm_read32(ctrl + 0x19A0 + 26 * 4);
    vm_write32(slot + 0x54, (t_use_s54 & ~mask) | (s_use_held ? mask : 0));
    vm_write32(slot + 0x58, (t_use_s58 & ~mask) | (pressed ? mask : 0));
    { float h = (float)s_use_since; uint32_t u; memcpy(&u, &h, 4); vm_write32(ctrl + 0x19A0 + 26 * 4, u); }
    static int logged = 0;
    if (pressed && logged++ < 20) fprintf(stderr, "[use] interact pressed (player 0x%08X)%c", player, 10);
}
extern "C" void rfom_use_end(void)
{
    if (t_use_depth > 0) t_use_depth--;
    if (t_use_depth || !t_use_slot) return;
    const uint32_t m = 0x04000000u, slot = t_use_slot;
    vm_write32(slot + 0x54, (vm_read32(slot + 0x54) & ~m) | (t_use_s54 & m));
    vm_write32(slot + 0x58, (vm_read32(slot + 0x58) & ~m) | (t_use_s58 & m));
    vm_write32(t_use_ctrl + 0x19A0 + 26 * 4, t_use_hold);
    t_use_slot = 0;
}
/* v154: breaking free from a grab (Menial etc.). func_00294318 is the game's
 * "how hard are the sticks being shaken" meter: over the last moments of the
 * controller history it sums |change| of both sticks' X and Y (slot+0x40..0x4C)
 * weighted by frame time, into *out. On PS3 you shake both sticks; on keyboard
 * & mouse only the mouse (fed to the right stick) should be needed, so with no
 * controller the meter counts double -- the mouse alone does what both sticks
 * did. RFOM_GRAB_MOUSE_SCALE overrides the factor. A controller is untouched. */
/* v159: the grab escape meter on keyboard & mouse is the MOUSE alone. The
 * game's meter (func_00294318) sums both sticks' movement over the last
 * window_s seconds (x frame time); WASD (on/off keys) dominated it and the
 * smoothed mouse stick barely registered. With no controller the reading is
 * replaced by the mouse travel over the same window, scaled so vigorous
 * shaking (~3000 counts/s) matches flicking both sticks hard (~32 stick
 * units/s x 1/30 s). WASD no longer counts. RFOM_GRAB_MOUSE_K overrides the
 * scale (per count), RFOM_GRAB_MOUSE=0 = the game's own meter.
 * logs\grab.txt: game reading vs mouse reading, every 100 ms while it runs. */
extern "C" volatile unsigned long long g_kbm_mouse_abs;
extern "C" void rfom_waggle(uint32_t out_ea, double window_s)
{
    if (!out_ea) return;
    static int en = -1; static double k = 0;
    if (en < 0) { const char* e = getenv("RFOM_GRAB_MOUSE"); en = e ? atoi(e) : 1;
                  const char* q = getenv("RFOM_GRAB_MOUSE_K"); k = q ? atof(q) : 3.75e-5; }   /* v159c: ~2-3 s of hard shaking */
    /* mouse travel history: (ms, cumulative counts), one sample per call */
    static ULONGLONG ht[256]; static unsigned long long hc[256]; static int hn = 0, hi = 0;
    const ULONGLONG now = GetTickCount64();
    const unsigned long long cur = g_kbm_mouse_abs;
    ht[hi] = now; hc[hi] = cur; hi = (hi + 1) & 255; if (hn < 256) hn++;
    if (!(window_s > 0)) window_s = 1.0;
    if (window_s > 5) window_s = 5;
    if (window_s < 4) window_s = 4;   /* v159c: mouse looks back 4 s, so a harder setting stays reachable */
    unsigned long long base = cur;
    for (int j = 1; j <= hn; j++) {
        const int x = (hi - j) & 255;
        if (now - ht[x] > (ULONGLONG)(window_s * 1000.0)) break;
        base = hc[x];
    }
    const double mouse = (double)(cur - base) * k;
    uint32_t w = vm_read32(out_ea); float f; memcpy(&f, &w, 4);
    const int kbm = g_rfom_input_kbm != 0 || now - g_ml_kbm_ms < 500;   /* keyboard pad fed port 0 recently */
    { static int n = 0; static ULONGLONG last = 0;
      if ((f > 0 || mouse > 0) && n < 3000 && now - last >= 100 && rfom_stats_log()) { last = now;
        if (FILE* lf = fopen("logs\\grab.txt", n++ ? "a" : "w")) {
            fprintf(lf, "t=%llu kbm=%d window=%.2f game=%.4f mouse=%.4f\n", (unsigned long long)now, kbm, window_s, f, mouse); fclose(lf); } } }
    if (!kbm || !en) return;
    f = (float)mouse; memcpy(&w, &f, 4); vm_write32(out_ea, w);
}
/* v160b diag: menu probe (front end). To put a mouse pointer on the menus
 * the port needs the menu's "highlighted item" variable. Each time an arrow
 * key (or W/S) is pressed in the front end, guest RAM is copied, and 400 ms
 * later compared: every byte / halfword / word that moved by exactly +1 on
 * Down/Right or -1 on Up/Left scores a point (and loses one on a wrong move).
 * The best candidates go to logs\menuprobe.txt after every press.
 * RFOM_MENU_PROBE=0 disables. */
static DWORD WINAPI menu_probe_thread(LPVOID)
{
    /* v160g: the highlight is "some value that is a function of the
     * position". Position p follows the presses (Down +1, Up -1, from 0).
     * Every word that changed on the first press is recorded after each press;
     * the ones whose value is the same whenever p is the same, and different
     * whenever p differs, are what the menu keeps (an index, an item pointer
     * or a position -- whatever form). logs\menuprobe.txt after each press. */
    extern uint8_t* vm_base;
    std::vector<uint32_t> ea; std::vector<std::vector<uint32_t>> vals; std::vector<int> pos;
    int was[4] = { 0, 0, 0, 0 }, p = 0;
    const int vks[4][2] = { { VK_DOWN, 'S' }, { VK_UP, 'W' }, { VK_RIGHT, 'D' }, { VK_LEFT, 'A' } };
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> snap; ULONGLONG snap_t = 0;
    auto focused = []() { HWND fg = GetForegroundWindow(); DWORD pid = 0; if (fg) GetWindowThreadProcessId(fg, &pid); return pid == GetCurrentProcessId(); };
    auto rd = [&](uint32_t a) { const uint8_t* q = vm_base + a; return (uint32_t)((q[0] << 24) | (q[1] << 16) | (q[2] << 8) | q[3]); };
    for (;;) {
        Sleep(10);
        if (!vm_base) continue;
        if (pos.empty() && GetTickCount64() - snap_t > 2000 && focused()) {
            snap.clear(); size_t total = 0;
            for (uintptr_t q = 0x10000; q < 0xC0000000u; ) {
                MEMORY_BASIC_INFORMATION mi;
                if (!VirtualQuery(vm_base + q, &mi, sizeof mi)) break;
                uintptr_t end = (uintptr_t)((uint8_t*)mi.BaseAddress + mi.RegionSize) - (uintptr_t)vm_base;
                if (end > 0xC0000000u) end = 0xC0000000u;
                if (mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                    (mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && total + (end - q) <= (768u << 20)) {
                    snap.push_back({ (uint32_t)q, std::vector<uint8_t>(vm_base + q, vm_base + end) });
                    total += end - q;
                }
                q = end;
            }
            snap_t = GetTickCount64();
        }
        int dir = 0;
        for (int k = 0; k < 4; k++) {
            const int d = (GetAsyncKeyState(vks[k][0]) & 0x8000) || (GetAsyncKeyState(vks[k][1]) & 0x8000);
            if (d && !was[k]) dir = (k == 0 || k == 2) ? 1 : -1;
            was[k] = d;
        }
        if (!dir || !focused()) continue;
        if (pos.empty()) {
            if (snap.empty()) continue;
            pos.push_back(0);                               /* the baseline */
            Sleep(500);
            for (auto& r : snap) {
                const uint8_t* o = r.second.data(); const uint8_t* n = vm_base + r.first;
                for (size_t i = 0; i + 4 <= r.second.size(); i += 4)
                    if (*(const uint32_t*)(o + i) != *(const uint32_t*)(n + i) && ea.size() < 4000000) {
                        ea.push_back((uint32_t)(r.first + i));
                        vals.push_back({ (uint32_t)((o[i] << 24) | (o[i + 1] << 16) | (o[i + 2] << 8) | o[i + 3]) });
                    }
            }
            snap.clear(); snap.shrink_to_fit();
            p += dir; pos.push_back(p);
            for (size_t c = 0; c < ea.size(); c++) vals[c].push_back(rd(ea[c]));
        } else {
            Sleep(500);
            p += dir; pos.push_back(p);
            for (size_t c = 0; c < ea.size(); c++) vals[c].push_back(rd(ea[c]));
        }
        /* consistency: same p -> same value, different p -> different value */
        int ndist = 0; { int seen[64] = {0}; for (int q : pos) if (q >= -32 && q < 32 && !seen[q + 32]++) ndist++; }
        std::vector<size_t> good;
        for (size_t c = 0; c < ea.size(); c++) {
            uint32_t byp[64]; bool have[64] = {false}; bool ok = true;
            for (size_t k = 0; k < pos.size() && ok; k++) {
                const int q = pos[k] + 32; if (q < 0 || q >= 64) continue;
                if (have[q] && byp[q] != vals[c][k]) ok = false;
                byp[q] = vals[c][k]; have[q] = true;
            }
            for (int x = 0; x < 64 && ok; x++) for (int y = x + 1; y < 64 && ok; y++)
                if (have[x] && have[y] && byp[x] == byp[y]) ok = false;
            if (ok) good.push_back(c);
        }
        /* v160h: once all positions were seen twice: dump the objects the
         * pointer-type candidates point at, the memory around the holders,
         * and catch the code that writes the first holder (debug-register
         * write watch on every thread, 20 s -- keep pressing up/down). */
        static int dumped = 0;
        if (!dumped && pos.size() >= 13 && !good.empty()) {
            dumped = 1;
            if (FILE* f = fopen("logs\\menudump.txt", "w")) {
                auto hexdump = [&](uint32_t base, uint32_t len) {
                    for (uint32_t o = 0; o < len; o += 16) {
                        fprintf(f, "  %08X:", base + o);
                        for (uint32_t k = 0; k < 16; k += 4) fprintf(f, " %08X", rd(base + o + k));
                        fprintf(f, "  |");
                        for (uint32_t k = 0; k < 16; k += 4) { uint32_t u = rd(base + o + k); float fv; memcpy(&fv, &u, 4);
                            if (fv == fv && fabsf(fv) > 1e-4f && fabsf(fv) < 1e6f) fprintf(f, " %10.4f", fv); else fprintf(f, " %10s", "."); }
                        fputc('\n', f);
                    } };
                for (size_t gi = 0; gi < good.size(); gi++) {
                    const size_t c = good[gi];
                    fprintf(f, "== holder 0x%08X\n", ea[c]); hexdump((ea[c] & ~15u) - 0x100, 0x200);
                    std::vector<uint32_t> seenv;
                    for (uint32_t v : vals[c]) {
                        if (v < 0x10000 || v >= 0xC0000000u) continue;
                        if (std::find(seenv.begin(), seenv.end(), v) != seenv.end()) continue;
                        seenv.push_back(v);
                        fprintf(f, "== object 0x%08X (from holder 0x%08X)\n", v, ea[c]); hexdump(v & ~15u, 0x180);
                    }
                }
                fclose(f);
            }
            /* write watch on the first pointer-like holder */
            uint32_t h = 0;
            for (size_t gi = 0; gi < good.size() && !h; gi++) if (vals[good[gi]][1] >= 0x10000 && vals[good[gi]][1] < 0xC0000000u) h = ea[good[gi]];
            if (h) {
                static PVOID vh = NULL; if (!vh) vh = AddVectoredExceptionHandler(1, pw_veh);
                s_pw_n = 0; s_pw_on = 1;
                DWORD64 aw[4] = { (DWORD64)(vm_base + h), 0, 0, 0 };
                static DWORD tids[512]; int nt = 0;
                { HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 te; te.dwSize = sizeof te;
                  if (sn != INVALID_HANDLE_VALUE && Thread32First(sn, &te)) {
                      do { if (te.th32OwnerProcessID == GetCurrentProcessId() && te.th32ThreadID != GetCurrentThreadId() && nt < 512) tids[nt++] = te.th32ThreadID; } while (Thread32Next(sn, &te)); }
                  if (sn != INVALID_HANDLE_VALUE) CloseHandle(sn); }
                for (int i = 0; i < nt; i++) pw_set(tids[i], aw, 1);
                Sleep(20000);
                const DWORD64 z[4] = { 0, 0, 0, 0 }; for (int i = 0; i < nt; i++) pw_set(tids[i], z, 0);
                Sleep(50); s_pw_on = 0;
                const DWORD64 mb = (DWORD64)GetModuleHandleA(NULL);
                if (FILE* f = fopen("logs\\menudump.txt", "a")) {
                    fprintf(f, "== accesses to holder 0x%08X (module base 0x%llX)\n", h, (unsigned long long)mb);
                    for (LONG i = 0; i < s_pw_n && i < 128; i++)
                        fprintf(f, "rva=0x%llX hits=%ld tid=%lu\n", (unsigned long long)(s_pw_hits[i].rip - mb), s_pw_hits[i].n, s_pw_hits[i].tid);
                    fclose(f);
                }
            }
        }
        if (FILE* f = fopen("logs\\menuprobe.txt", "w")) {
            fprintf(f, "presses=%zu positions:", pos.size() - 1);
            for (int q : pos) fprintf(f, " %d", q);
            fprintf(f, "\ntracked=%zu consistent=%zu (positions seen %d)\n", ea.size(), good.size(), ndist);
            for (size_t i = 0; i < good.size() && i < 300; i++) {
                const size_t c = good[i];
                fprintf(f, "ea=0x%08X:", ea[c]);
                for (uint32_t v : vals[c]) fprintf(f, " %08X", v);
                fputc('\n', f);
            }
            fclose(f);
        }
    }
    return 0;
}
/* v160p: the front-end menus are Anark scenes; their button hints are plain
 * strings in the loaded scene data, "O - BACK" and "X - SELECT", and the
 * text renderer turns the "O - " / "X - " prefix into the button picture.
 * Rewritten in place (same length, so nothing in the scene moves) whenever
 * a scene is loaded: "ESC BACK", "SPC SELECT" -- no prefix, so plain words.
 * Scans guest RAM every 2 s (front end only). RFOM_FE_HINTS=0 disables. */
static DWORD WINAPI fe_hints_thread(LPVOID)
{
    extern uint8_t* vm_base;
    static const struct { const char* from; const char* to; } rp[] = {
        { "O - BACK", "ESC BACK" }, { "X - SELECT", "SPC SELECT" },
    };
    int total = 0;
    for (;;) {
        Sleep(250);
        if (!vm_base) continue;
        int n = 0;
        for (uintptr_t q = 0x40000000u; q < 0x50000000u; ) {
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery(vm_base + q, &mi, sizeof mi)) break;
            uintptr_t end = (uintptr_t)((uint8_t*)mi.BaseAddress + mi.RegionSize) - (uintptr_t)vm_base;
            if (end > 0x50000000u) end = 0x50000000u;
            if (mi.State == MEM_COMMIT && (mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
                uint8_t* bp = vm_base + q; const size_t len = end - q;
                /* v160q: also the UTF-16 (big-endian) copies the text renderer may keep */
                for (size_t i = 2; i + 26 < len; i += 2) {
                    if (bp[i] != 0 || (bp[i + 1] != 'O' && bp[i + 1] != 'X')) continue;
                    for (auto& r : rp) {
                        const size_t L = strlen(r.from); size_t k = 0;
                        for (; k < L && i + 2 * k + 1 < len; k++) if (bp[i + 2 * k] != 0 || bp[i + 2 * k + 1] != (uint8_t)r.from[k]) break;
                        if (k == L && i + 2 * L + 1 < len && bp[i + 2 * L] == 0 && bp[i + 2 * L + 1] == 0) {
                            for (k = 0; k < L; k++) bp[i + 2 * k + 1] = (uint8_t)r.to[k];
                            n++; static int u16 = 0; if (u16++ < 5) fprintf(stderr, "[menu] UTF-16 hint at 0x%08X%c", (unsigned)(q + i), 10);
                        }
                    }
                }
                for (size_t i = 1; i + 12 < len; i++) {
                    if (bp[i] != 'O' && bp[i] != 'X') continue;
                    if (bp[i - 1] != 0x00 && bp[i - 1] != 0xFF) continue;
                    for (auto& r : rp) {
                        const size_t L = strlen(r.from);
                        if (i + L < len && !memcmp(bp + i, r.from, L) && bp[i + L] == 0) { memcpy(bp + i, r.to, L); n++;
                            static int a8 = 0; if (a8++ < 30) fprintf(stderr, "[menu] hint at 0x%08X%c", (unsigned)(q + i), 10); }
                    }
                }
            }
            q = end;
        }
        if (n) { total += n; static int said = 0; if (said++ < 10) fprintf(stderr, "[menu] %d button hint(s) -> key names (%d so far)%c", n, total, 10); }
    }
    return 0;
}
static void menu_probe_start(void)
{
    { char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
      const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
      const char* eh = getenv("RFOM_FE_HINTS");
      if (!_stricmp(b, "ResistanceFoM.exe") && eh && atoi(eh)) CreateThread(NULL, 0, fe_hints_thread, NULL, 0, NULL); }   /* v160r: off (the scene strings are not what is drawn) */
    char mp[MAX_PATH] = ""; GetModuleFileNameA(NULL, mp, MAX_PATH);
    const char* b = strrchr(mp, '\\'); b = b ? b + 1 : mp;
    const char* e = getenv("RFOM_MENU_PROBE");   /* v160i: off unless RFOM_MENU_PROBE=1 */
    if (_stricmp(b, "ResistanceFoM.exe") || !e || !atoi(e)) return;
    CreateThread(NULL, 0, menu_probe_thread, NULL, 0, NULL);
}
/* v161 diag: the black screen after the Grimsby door lever -- the main
 * thread loops in func_0002F54C waiting for a file job (func_00043488 opens
 * the path at job+0x1C, func_000434DC steps it; state at +4, handle +0x11C).
 * Log each open, and the job's state once a second while it is polled. */
extern "C" void rfom_ld_open(uint32_t job)
{
    extern uint8_t* vm_base;
    char path[256]; int k = 0;
    for (; k < 255; k++) { const char c = (char)vm_base[job + 0x1C + k]; if (!c) break; path[k] = c; }
    path[k] = 0;
    fprintf(stderr, "[loadjob] open job=0x%08X '%s'%c", job, path, 10);
}
extern "C" void rfom_ld_vcall(uint32_t fn, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t obj)
{
    extern uint8_t* vm_base;
    char path[128]; int k = 0;
    if (a4 && a4 < 0xC0000000u) for (; k < 127; k++) { const char c = (char)vm_base[a4 + k]; if (!c || c < 32 || c > 126) break; path[k] = c; }
    path[k] = 0;
    static int n = 0;
    if (n++ < 60) fprintf(stderr, "[loadjob] vfs open fn=0x%08X obj=0x%08X path='%s' r5=0x%X r6=0x%X%c", fn, obj, path, a5, a6, 10);
    if (n <= 2 && obj) {   /* v161c: the IO object's three mount roots and their device ids (func_000DAF10) */
        auto str = [&](uint32_t ea, char* o) { int i = 0; for (; i < 250; i++) { const char c = (char)vm_base[ea + i]; if (!c) break; o[i] = (c >= 32 && c < 127) ? c : '?'; } o[i] = 0; };
        char m0[256], m1[256], m2[256]; str(obj + 5, m0); str(obj + 0x10A, m1); str(obj + 0x20A, m2);
        fprintf(stderr, "[loadjob] io mounts: '%s' -> 0x%X | '%s' -> 0x%X | '%s' -> 0x%X | +534=0x%X +105=%d +4=%d%c",
                m0, vm_read32(obj + 0x528), m1, vm_read32(obj + 0x52C), m2, vm_read32(obj + 0x530), vm_read32(obj + 0x534),
                vm_base[obj + 0x105], vm_base[obj + 4], 10);
    }
    if (n <= 2 && obj) {   /* v161d: the 64 open-file slots (func_000DCF48 needs one with +0x110 == 0) */
        const uint32_t t = vm_read32(obj + 0x534);
        for (int i = 0; i < 64 && t; i++) {
            const uint32_t e = t + i * 0x138; char nm[256]; int k = 0;
            for (; k < 200; k++) { const char c = (char)vm_base[e + k]; if (!c) break; nm[k] = (c >= 32 && c < 127) ? c : '?'; }
            nm[k] = 0;
            fprintf(stderr, "[loadjob] slot %2d use=0x%X st=0x%X +104=0x%X +108=0x%X +10C=0x%X +114=0x%X '%s'%c", i, vm_read32(e + 0x110), vm_read32(e + 0x100),
                    vm_read32(e + 0x104), vm_read32(e + 0x108), vm_read32(e + 0x10C), vm_read32(e + 0x114), nm, 10);
        }
        const uint32_t r = vm_read32(obj + 0x538); int busy = 0;
        for (int i = 0; i < 64 && r; i++) busy += vm_read32(r + i * 8 + 4) != 0;
        fprintf(stderr, "[loadjob] request slots busy: %d of 64%c", busy, 10);
    }
}
extern "C" void rfom_ld_vret(int32_t r)
{
    static int n = 0;
    if (n++ < 60) fprintf(stderr, "[loadjob] vfs open -> %d (0x%X)%c", r, (uint32_t)r, 10);
}
/* v161e: inside func_000DDA18 (game IO async open): 1 = device from func_000DAF10 (dir, name), 2 = file/request slot, 3 = device open result */
static void rfom_ld_str(uint32_t ea, char* out, int n)
{
    int i = 0;
    if (ea) for (; i < n - 1; i++) { const char c = (char)vm_read8(ea + i); if (!c) break; out[i] = (c >= 32 && c < 127) ? c : '?'; }
    out[i] = 0;
}
/* v161f FIX: func_000D9B9C splits paths it doesn't recognise after the 2nd '/', so
   '/dev_hdd1/cache/BCUS98107/hdd1_movie_stash' becomes dir '/dev_hdd1' and func_000DAF10 finds no
   device (0) -> the open fails forever (Grimsby lever black screen). If that happens, re-split the
   path against the IO object's own mount roots and return that mount's device. */
extern "C" uint32_t rfom_ld_fixdev(uint32_t obj, uint32_t dir_ea, uint32_t name_ea)
{
    char d[256], f[256], full[520];
    rfom_ld_str(dir_ea, d, 256); rfom_ld_str(name_ea, f, 256);
    snprintf(full, sizeof full, "%s/%s", d, f[0] == '/' ? f + 1 : f);
    static const uint32_t roots[3] = { 5, 0x10A, 0x20A }, devs[3] = { 0x528, 0x52C, 0x530 };
    int best = -1; size_t bl = 0;
    for (int k = 0; k < 3; k++) {
        char m[256]; rfom_ld_str(obj + roots[k], m, 256);
        const size_t ml = strlen(m);
        if (ml && ml > bl && !strncmp(full, m, ml) && full[ml] == '/' && vm_read32(obj + devs[k])) { best = k; bl = ml; }
    }
    if (best < 0) { fprintf(stderr, "[loadjob] fixdev: no mount for '%s'%c", full, 10); return 0; }
    const char* rest = full + bl + 1;
    for (size_t i = 0; i < 255; i++) { vm_write8(dir_ea + (uint32_t)i, (uint8_t)(i < bl ? full[i] : 0)); if (i >= bl) break; }
    const size_t rl = strlen(rest);
    for (size_t i = 0; i <= rl && i < 255; i++) vm_write8(name_ea + (uint32_t)i, (uint8_t)rest[i]);
    const uint32_t dev = vm_read32(obj + devs[best]);
    fprintf(stderr, "[loadjob] fixdev: '%s' -> dir='%.*s' name='%s' device=0x%X%c", full, (int)bl, full, rest, dev, 10);
    return dev;
}
extern "C" void rfom_ld_step(int tag, uint32_t a, uint32_t b, uint32_t c)
{
    static int n = 0;
    if (tag < 4 && n++ >= 90) return;
    if (tag == 1) {
        char d[256], f[256]; rfom_ld_str(b, d, 256); rfom_ld_str(c, f, 256);
        fprintf(stderr, "[loadjob] ioopen device=0x%X dir='%s' name='%s'%c", a, d, f, 10);
    } else if (tag == 4 || tag == 5) {
        static int m = 0; if (m++ >= 40) return;
        char r[256], q[256]; rfom_ld_str(a, r, 256); rfom_ld_str(b, q, 256);
        fprintf(stderr, "[loadjob] split root%s='%s' path='%s'%c", tag == 4 ? "+8" : "+C", r, q, 10);
    } else if (tag == 2) {
        fprintf(stderr, "[loadjob] ioopen fileslot=%d reqslot=%d%c", (int32_t)a, (int32_t)b, 10);
    } else {
        fprintf(stderr, "[loadjob] ioopen dev open -> %d (0x%X) slot=0x%X dev=0x%X%c", (int32_t)a, a, b, c, 10);
    }
}
extern "C" void rfom_ld_poll(uint32_t job, int)
{
    static ULONGLONG last = 0; static uint32_t lj = 0;
    const ULONGLONG now = GetTickCount64();
    if (job == lj && now - last < 1000) return;
    last = now; lj = job;
    fprintf(stderr, "[loadjob] poll job=0x%08X state=%d handle=%d +10=0x%X +14=0x%X +18=0x%X +120=0x%X%c", job,
            (int)vm_read32(job + 4), (int)vm_read32(job + 0x11C), vm_read32(job + 0x10), vm_read32(job + 0x14),
            vm_read32(job + 0x18), vm_read32(job + 0x120), 10);
}
extern "C" uint64_t rfom_movie_evwait_us(void)
{
    static long long us = -1;
    if (us < 0) { const char* e = getenv("RFOM_MOVIE_EVWAIT_MS"); us = (e ? atoll(e) : 100) * 1000; if (us < 0) us = 0; }
    return (uint64_t)us;
}

/* F3: the movie Demuxer's input wait (func_005F2AF4) sleeps 1 ms per poll until the
 * file stream hands it a packet or reports EOF, without looking at the Demuxer's own
 * stop flag. When a movie is skipped, the streaming threads are joined first; a
 * Demuxer caught starving at that moment waits forever and the main thread's join on
 * it never returns. After RFOM_MOVIE_DEMUX_WAIT_MS (default 100, 0 = original
 * unbounded wait) the step returns "nothing read" instead, so the worker loop
 * re-checks its stop flag and simply calls the step again otherwise. */
static thread_local ULONGLONG s_dmx_t0;
extern "C" void rfom_demux_wait_begin(void) { s_dmx_t0 = GetTickCount64(); }
extern "C" int rfom_demux_wait_spin(void)
{
    static long long ms = -1;
    if (ms < 0) { const char* e = getenv("RFOM_MOVIE_DEMUX_WAIT_MS"); ms = e ? atoll(e) : 100; if (ms < 0) ms = 0; }
    if (!ms) return 0;
    const ULONGLONG now = GetTickCount64();
    if (now - s_dmx_t0 < (ULONGLONG)ms) return 0;
    static volatile long logged = 0;
    if (InterlockedIncrement(&logged) <= 8)
        fprintf(stderr, "[demux-wait] no input for %llu ms, returning to the worker loop%c", (unsigned long long)(now - s_dmx_t0), 10);
    s_dmx_t0 = now;
    return 1;
}

extern "C" void ps3_load_prx_modules(void)
{
    ps3_hle_register_ctx(0xFC52A7A9u, "sys_game_process_exitspawn", hle_game_process_exitspawn);
    menu_probe_start();   /* v160b diag */
#ifdef _WIN32
    { static char dbgpath[1024];
      const char* dp = getenv("PS3_DEBUG");
      s_dbg_main_tid = GetCurrentThreadId();
      { const char* mc = getenv("RFOM_MAIN_CORE");
        if (!mc || atoi(mc)) CreateThread(NULL, 0, main_core_keeper, NULL, 0, NULL); }
      pcore_hot_start();
      if (dp && *dp) { snprintf(dbgpath, sizeof dbgpath, "%s", dp);
                       CreateThread(NULL, 0, debug_console, dbgpath, 0, NULL); } }
    if (getenv("WATCHDOG_AT")) CreateThread(NULL, 0, hang_watchdog, NULL, 0, NULL);
    if (getenv("FREEZE_RELAUNCH")) CreateThread(NULL, 0, freeze_relauncher, NULL, 0, NULL);
    CreateThread(NULL, 0, movie_watchdog, NULL, 0, NULL);   /* v126: logs\\moviehang_*.txt */
    rfom_cover_release_start();                             /* seamless level switch */
#endif
}

/* ---------------------------------------------------------------------------
 * Example: Override a specific NID
 *
 * The module system resolves function imports by NID.  To replace a default
 * HLE stub with custom logic, register your function at init time.
 * -----------------------------------------------------------------------*/

/*
 * Example: override cellGcmSetFlipMode (NID 0xA53D12AE) to force vsync.
 *
 *   static void my_cellGcmSetFlipMode(u32 mode)
 *   {
 *       printf("[hook] cellGcmSetFlipMode: forcing VSYNC (was %u)\n", mode);
 *       // Force vsync regardless of what the game requested
 *       cellGcmSetFlipMode(CELL_GCM_DISPLAY_VSYNC);
 *   }
 *
 * Then in your init code:
 *
 *   ps3::modules::override_nid(0xA53D12AE,
 *       reinterpret_cast<void*>(my_cellGcmSetFlipMode));
 */

/* ---------------------------------------------------------------------------
 * Example: Hook into module loading
 *
 * You can intercept cellSysmoduleLoadModule to perform custom actions
 * when a particular module is loaded.
 * -----------------------------------------------------------------------*/

/*
 *   static s32 my_loadmodule_hook(u16 id)
 *   {
 *       printf("[hook] Module 0x%04X loaded\n", id);
 *
 *       if (id == CELL_SYSMODULE_AUDIO) {
 *           // Perform custom audio backend initialization
 *           init_my_audio_backend();
 *       }
 *
 *       // Call the original implementation
 *       return cellSysmoduleLoadModule(id);
 *   }
 */

/* ---------------------------------------------------------------------------
 * Game-specific patches
 *
 * Sometimes you need to patch recompiled code at specific addresses.
 * Use the patch system to modify behavior without editing generated code.
 * -----------------------------------------------------------------------*/

/*
 *   // Skip an integrity check at guest address 0x00812FA0
 *   ps3::patches::nop_range(0x00812FA0, 0x00812FB0);
 *
 *   // Replace a function call with a direct return
 *   ps3::patches::force_return(0x009A1000, 0);  // return 0
 */

/* Discord Rich Presence (rfom_pcextra.cpp): the selected campaign difficulty, the word the dynamic-difficulty code
 * above reads (0x1033CB00). It indexes the per-difficulty table at 0x1004052C (56-byte entries): base d 2.5 / 5.0 /
 * 8.5 / 10.5 for 1..4 = Easy / Medium / Hard / Superhuman (Hard's 8.5, min 7, max 11 match the v164 notes).
 * 0 = not known (front end, or a value outside 1..4). Level program only. */
extern "C" int rfom_difficulty_id(void)
{
    const uint32_t d = vm_read32(0x1033CB00u);
    return (d >= 1 && d <= 4) ? (int)d : 0;
}

/* RFOM_NATIVE_BUCKETER (default off, 1 = on; York 011001: ON slower 3/3, -3.6 fps): func_00070408 sorts the frame's
 * draw items by kicking IGG::SpuBucketer (SPU job 2c35198139bb) and polling
 * until it is done. The job runs here instead, natively and inline (the PPU
 * waited for it anyway): project/rfom_bucketer.h, checked byte for byte against
 * the lifted job by tests/native_ce/bucketer_fixture. The hook sits after the
 * table memset and jumps to the function's exit, so the job-manager calls, the
 * shared job list reset (every user of that list resets it first), the handle
 * store (read by nobody) and the poll are skipped. Params and the work counter
 * are left as the PPU + SPU would leave them. TOC cells: see docs ledger R1.md. */
#include "rfom_bucketer.h"
extern "C" int rfom_native_bucketer(ppu_context* ctx, uint32_t toc)
{
    (void)ctx;
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("RFOM_NATIVE_BUCKETER");
        on = (e && e[0] == '1');
        fprintf(stderr, "[bucketer] native IGG::SpuBucketer %s\n", on ? "on" : "off (SPU job)");
    }
    if (!on) return 0;
    const uint32_t table = vm_read32(toc - 0x7FEC), desc = vm_read32(toc - 0x7FB0);
    const uint32_t counter = vm_read32(toc - 0x7FAC), params = vm_read32(toc - 0x7FA4);
    vm_write32(params + 0, desc);
    vm_write32(params + 4, table);
    vm_write32(params + 8, counter);
    vm_write32(counter + 0, 0);   /* work items left: the one job took it */
    vm_write32(counter + 4, 1);   /* next work index */
    static thread_local std::vector<uint8_t> scratch(RFOM_BUCKETER_MAX * 16);
    rfom_bucketer_run(vm_base, desc, table, scratch.data());
    return 1;
}