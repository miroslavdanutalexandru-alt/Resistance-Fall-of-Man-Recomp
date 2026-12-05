/*
 * ps3recomp - cellFs VFS (sys_fs HLE)
 *
 * Backs the game's file I/O with the real host filesystem so it can load its
 * data/config/assets. Guest PS3 paths (/dev_bdvd/..., /app_home/..., /dev_hdd0,
 * etc.) are translated to a host root (the game directory that contains
 * PS3_GAME), set by the boot harness from the EBOOT path (or $PS3_VFS_ROOT).
 *
 * Only the calls the boot actually imports are implemented:
 *   cellFsOpen/Close/Read/Write/Lseek/Stat/Fstat/Opendir/Readdir/Closedir/
 *   Mkdir/Rmdir/Unlink/Fsync.
 *
 * Context-aware HLE: guest pointers (path, buffers, out params) are read/written
 * through vm_base in big-endian.
 */
#define PPU_NO_INLINE_STORES  /* declares the out-of-line vm_write32/64 below */
#include "ppu_recomp.h"      /* ppu_context */
#include "../../libs/filesystem/edat.h"
#include "../../libs/system/lang_fallback.h"
#include "ps3emu/nid.h"      /* ps3_compute_nid */
#include "ps3emu/guest_call.h" /* ps3_invoke_guest: AIO completion is a guest OPD */
#include "sdata_decrypt.h"   /* SDATA/EDAT (NPD) decryption for cellFsSdataOpen */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <deque>
#include <string>
#include <chrono>
#include <condition_variable>
#include <sys/stat.h>
#include "../platform/win32_dirent.h"   /* <dirent.h>, or a Win32 stand-in */

/* Guest-resolving host backtrace (ppu_loader.cpp). Must be declared at file scope:
 * `extern "C"` inside a function body is ill-formed in C++. */
extern "C" void ydkj_host_bt(const char* tag);
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>          /* open/close on MinGW */
#else
#include <unistd.h>
#endif
#ifndef O_BINARY
#define O_BINARY 0       /* POSIX has no text/binary distinction */
#endif

/* 64-bit file offsets and sizes. Windows is LLP64: `long` is 32 bits, so
 * fseek(long)/ftell and `struct stat` (st_size is a 32-bit _off_t on MinGW, and
 * stat() is stat64i32) cannot express a file past 2 GiB. Disc archives are
 * routinely bigger: Lseek truncated the offset, Fstat's size came from ftell's
 * overflow result and Stat's from the 32-bit wrapper, and what those return
 * differs between CRTs: MinGW-w64's own stat() wrapper (msvcrt builds) fails
 * with EOVERFLOW, UCRT's _stat64i32 (llvm-mingw) returns the size truncated, so
 * the same title took different paths depending on the toolchain. POSIX LP64
 * is unaffected. */
#ifdef _WIN32
#  define FS_SEEK64(f, o, w) _fseeki64((f), (int64_t)(o), (w))
#  define FS_TELL64(f)       ((int64_t)_ftelli64(f))
typedef struct _stat64 fs_stat64_t;
/* _stat64 rejects a trailing slash (MinGW's stat wrapper stripped it). */
static int FS_STAT64(const char* p, fs_stat64_t* s)
{
    char t[1100]; size_t n = strlen(p);
    if (n >= sizeof t) return _stat64(p, s);
    memcpy(t, p, n + 1);
    while (n > 1 && (t[n - 1] == '/' || t[n - 1] == '\\') && t[n - 2] != ':') t[--n] = 0;
    return _stat64(t, s);
}
#else
#  define FS_SEEK64(f, o, w) fseeko((f), (off_t)(o), (w))
#  define FS_TELL64(f)       ((int64_t)ftello(f))
#  define FS_STAT64(p, s)    stat((p), (s))
typedef struct stat fs_stat64_t;
#endif

extern "C" uint8_t* vm_base;
extern "C" void ppu_guest_caller(char* out, size_t n);
extern "C" uint32_t ppu_vm_size;
extern "C" void     ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*));
extern "C" void     vm_write32(uint64_t a, uint32_t v);
extern "C" void     vm_write64(uint64_t a, uint64_t v);
#include "../platform/win32_backtrace.h"   /* RtlCaptureStackBackTrace / GetModuleHandleA on POSIX */
#include "ps3emu/log_first.h"
#include "../ps3_log.h"   /* ps3_diag_enabled (PORT_DIAG) */
/* Perf pass 9: the PS3_FSLOG* / FS_* diagnostic switches were a getenv() (UCRT environment lock + a
 * linear scan) several times per cellFsRead/Stat/Fstat while the game streams. Each call site now
 * reads its switch once (thread-safe function-local static, a copy so a later putenv cannot dangle);
 * the launcher sets them before start, so behaviour is unchanged. Path roots stay live getenv(). */
static const char* fs_env_dup(const char* n)
{
    const char* e = getenv(n);
    if (!e) return nullptr;
    const size_t len = strlen(e) + 1;
    char* c = (char*)malloc(len);
    if (c) memcpy(c, e, len);
    return c;
}
#define FS_DBG_ENV(n) ([]() -> const char* { static const char* const v_ = fs_env_dup(n); return v_; }())


/* Host root that the PS3 mount points map into (dir containing PS3_GAME). */
extern "C" const char* ppu_vfs_root = ".";

/* CELL_FS return / mode / flag constants. */
#define CELL_OK              0
#define CELL_FS_ENOENT       (-2147418106)   /* 0x80010006 -- was -2147418090, which is 0x80010016 = CELL_ENOTCONN, not ENOENT */
#define CELL_FS_EISDIR       (-2147418094)   /* 0x80010012 */
#define CELL_FS_EIO          (-2147418111)
#define CELL_FS_ENOSYS       (-2147418109)   /* 0x80010003 */
#define CELL_FS_EBADF        ((int32_t)0x8001002Au)
#define CELL_FS_S_IFDIR      0x4000u
#define CELL_FS_S_IFREG      0x8000u
#define CELL_FS_O_RDONLY     0
#define CELL_FS_O_WRONLY     1
#define CELL_FS_O_RDWR       2
/* Open flags: the PS3 SDK values (octal), byte for byte the set
 * libs/filesystem/cellFs.h declares. The hex guesses that used to be here
 * (O_CREAT 0x0200, O_TRUNC 0x0400, O_APPEND 0x0100) put the right numbers on
 * the wrong names -- 0x200 and 0x400 are TRUNC and APPEND, not CREAT and
 * TRUNC -- so a title opening a file with O_RDWR|O_CREAT (flags 0x42 =
 * 000002 | 000100) hit an unnamed bit and got a plain read-only open; the file
 * was never created. */
#define CELL_FS_O_CREAT      0x0040   /* 000100 */
#define CELL_FS_O_TRUNC      0x0200   /* 001000 */
#define CELL_FS_O_APPEND     0x0400   /* 002000 */
#define CELL_FS_O_EXCL       0x0080   /* 000200 */
#define CELL_FS_SEEK_SET     0
#define CELL_FS_SEEK_CUR     1
#define CELL_FS_SEEK_END     2
#define CELL_FS_TYPE_DIR     1
#define CELL_FS_TYPE_REG     2

/* ---- guest memory string helpers ---- */
static void guest_strcpy(char* dst, uint32_t gaddr, size_t cap)
{
    size_t i = 0;
    for (; i < cap - 1; i++) {
        if (ppu_vm_size && gaddr + i >= ppu_vm_size) break;
        char c = (char)vm_base[gaddr + i];
        if (!c) break;
        dst[i] = c;
    }
    dst[i] = 0;
}

/* Defined in runtime/syscalls/sys_fs.c -- shared by all three path
 * translators. (extern "C" is ill-formed at block scope.) reading: the caller
 * only reads the path, so a mods override may stand in for it. */
extern "C" void ps3_vfs_ps3game_fallback_ex(char* path, size_t cap, int reading);

/* Translate a guest path to a host path under ppu_vfs_root. Known PS3 mount
 * prefixes are stripped; the rest is appended to the root. reading: see above
 * -- false for anything that writes, creates, truncates or deletes. */
static void host_path(char* out, size_t cap, const char* guest, bool reading)
{
    const char* rel = guest;
    /* /dev_hdd0 overlays the installed game-update dir (a disc title patched to
     * e.g. v1.30 runs the update's EBOOT and reads its patchN.farc from
     * /dev_hdd0/game/<title>/), mirroring the PS3/RPCS3 layout: base data on
     * /dev_bdvd (disc), update data on /dev_hdd0. Set PS3_HDD0_ROOT to the host
     * dir that /dev_hdd0 maps into (the one containing game/<title>/). */
    static const char* hdd0_root = nullptr; static int hdd0_init = 0;
    if (!hdd0_init) { hdd0_root = getenv("PS3_HDD0_ROOT"); hdd0_init = 1; }
    if (hdd0_root && strncmp(guest, "/dev_hdd0/", 10) == 0) {
        snprintf(out, cap, "%s/%s", hdd0_root, guest + 10);
        for (char* p = out; *p; p++) if (*p == '\\') *p = '/';
        return;
    }

    /* /dev_hdd1 is the CACHE partition (cellSysCacheMount mounts it), and it
     * must be WRITABLE and separate from the disc mount: without its own root
     * the mount table below resolves /dev_hdd1 to <ppu_vfs_root>/cache/..., i.e.
     * into the read-only disc tree, so a title's first cache open fails and it
     * never creates its media threads. PS3_HDD1_ROOT selects the host dir, the
     * same convention as PS3_HDD0_ROOT. */
    static const char* hdd1_root = nullptr; static int hdd1_init = 0;
    if (!hdd1_init) { hdd1_root = getenv("PS3_HDD1_ROOT"); hdd1_init = 1; }
    if (hdd1_root && *hdd1_root && strncmp(guest, "/dev_hdd1/", 10) == 0) {
        snprintf(out, cap, "%s/%s", hdd1_root, guest + 10);
        for (char* p = out; *p; p++) if (*p == '\\') *p = '/';
        return;
    }

    /* /dev_flash is FIRMWARE, not game data — mapping it into the game root (the
     * old behaviour) makes every firmware lookup miss. YDKJ's FMOD asks for
     * /dev_flash/sys/external/flashMP3.pic and, on a miss, prints "mp3 failed to
     * load MP3 codec (are you using the correct flash?)" and then crashes.
     * Serve it from a real dev_flash tree instead ($PS3_DEV_FLASH, else RPCS3's). */
    if (strncmp(guest, "/dev_flash/", 11) == 0) {
        const char* fw = getenv("PS3_DEV_FLASH");
        if (!fw || !*fw) fw = "D:/recomp/tools/rpcs3/dev_flash";
        snprintf(out, cap, "%s/%s", fw, guest + 11);
        for (char* p = out; *p; p++) if (*p == '\\') *p = '/';
        return;
    }

    static const char* mounts[] = {
        "/dev_bdvd/", "/app_home/", "/dev_hdd0/", "/dev_hdd1/",
        "/dev_flash/", "/host_root/", "/dev_usb000/", "/dev_usb/"
    };
    for (size_t i = 0; i < sizeof(mounts)/sizeof(mounts[0]); i++) {
        size_t n = strlen(mounts[i]);
        if (strncmp(guest, mounts[i], n) == 0) { rel = guest + n; break; }
        /* Every mount above ends in '/', so a BARE device root never matched
         * its own mount: "/dev_bdvd" is not a prefix-match for "/dev_bdvd/".
         * It fell through to the strip-leading-slash case and resolved to
         * <root>/dev_bdvd, which does not exist -- so a title that opendirs or
         * stats the device to check the medium is present reads it as "no
         * disc". YDKJ does exactly that, 27 times a boot, and consequently
         * loaded none of its Scaleform UI or FMOD banks: no logos, no legal
         * screen, just a clear colour.
         *
         * libs/filesystem/cellFs.c already carries this fix (Tokyo Jungle hit
         * the same wall and retried forever); ppu_fs is the other half of the
         * split filesystem and never got it. Map the bare root to the mount
         * directory itself. */
        if (n > 1 && strncmp(guest, mounts[i], n - 1) == 0 && guest[n - 1] == '\0') {
            rel = guest + n - 1;   /* points at the NUL -> <root>/ */
            break;
        }
    }
    if (rel == guest && guest[0] == '/') rel = guest + 1;   /* strip leading '/' */
    snprintf(out, cap, "%s/%s", ppu_vfs_root, rel);
    for (char* p = out; *p; p++) if (*p == '\\') *p = '/';
    ps3_vfs_ps3game_fallback_ex(out, cap, reading ? 1 : 0);
}

/* ---- fd / dir handle table ----
 *
 * Guest threads open, read and close files concurrently (FIOS media threads,
 * audio bank loaders). The table used to be bare FILE* and DIR* arrays with no
 * lock: two opens could be handed the same fd (one stream lost), and a close
 * could fclose a FILE* another thread was still reading -- fread on a closed or
 * NULL stream, which the UCRT answers with invalid-parameter 0xC0000417 and
 * the process dies (Resistance 3, "fios mediathread").
 *
 * Each fd is now a refcounted entry. g_fd_lock guards only the table: a
 * handler takes a reference (FsRef) under it, then does its I/O without it, so
 * reads on different fds stay parallel. Close unlinks the fd and drops the
 * table's reference; the stream is closed when the last in-flight operation
 * lets go. A bad or closed fd answers CELL_FS_EBADF, as lv2 does. */
#define FS_MAX 256
struct FsEntry {
    FILE* f = nullptr;
    DIR*  d = nullptr;
    std::atomic<int32_t> refs{1};   /* the table's reference + one per in-flight op */
    std::mutex dir_mtx;             /* readdir on one DIR* is not thread-safe */
    uint8_t usm = 0;                /* an open .usm movie (read tracker) */
    char path[1024] = {};           /* file: guest path (diagnostics); dir: host path (readdir stat) */
    /* PORT_FS_PREFETCH read-ahead (read-only files over the open-warm cap only) */
    char* warm_host = nullptr;      /* host path, malloc'd; null = no read-ahead */
    uint64_t warm_size = 0;
    std::atomic<uint64_t> warm_next{0}, warm_end{0};   /* end of the last read; end of what was warmed */
};
static FsEntry* g_fds[FS_MAX];
static std::mutex g_fd_lock;

static void fs_entry_put(FsEntry* e)
{
    if (!e || e->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
    if (e->f) fclose(e->f);
    if (e->d) closedir(e->d);
    free(e->warm_host);
    delete e;
}

/* A reference to fd's entry for the length of one operation; empty if fd is
 * not an open file (dir == false) / directory (dir == true). */
struct FsRef {
    FsEntry* e = nullptr;
    FsRef(int fd, bool dir)
    {
        if (fd < 0 || fd >= FS_MAX) return;
        std::lock_guard<std::mutex> g(g_fd_lock);
        FsEntry* x = g_fds[fd];
        if (x && (dir ? x->d != nullptr : x->f != nullptr)) {
            x->refs.fetch_add(1, std::memory_order_relaxed);
            e = x;
        }
    }
    ~FsRef() { fs_entry_put(e); }
    FsRef(const FsRef&) = delete;
    FsRef& operator=(const FsRef&) = delete;
    explicit operator bool() const { return e != nullptr; }
    FsEntry* operator->() const { return e; }
};

static int fd_alloc(FsEntry* e)
{
    std::lock_guard<std::mutex> g(g_fd_lock);
    for (int i = 3; i < FS_MAX; i++) if (!g_fds[i]) { g_fds[i] = e; return i; }
    return -1;
}
/* On failure (-1) the stream stays the caller's to close. */
static int fd_alloc_file(FILE* f, const char* gpath = nullptr)
{
    FsEntry* e = new FsEntry;
    e->f = f;
    if (gpath) {
        snprintf(e->path, sizeof e->path, "%s", gpath);
        e->usm = strstr(gpath, ".usm") != nullptr;
    }
    const int fd = fd_alloc(e);
    if (fd < 0) { e->f = nullptr; delete e; }
    return fd;
}
static int fd_alloc_dir(DIR* d, const char* hpath)
{
    FsEntry* e = new FsEntry;
    e->d = d;
    snprintf(e->path, sizeof e->path, "%s", hpath);
    const int fd = fd_alloc(e);
    if (fd < 0) { e->d = nullptr; delete e; }
    return fd;
}
/* Unlinks fd from the table; the caller drops the returned (table) reference
 * with fs_entry_put. nullptr if fd is not an open file / directory. */
static FsEntry* fd_unlink(int fd, bool dir)
{
    if (fd < 0 || fd >= FS_MAX) return nullptr;
    std::lock_guard<std::mutex> g(g_fd_lock);
    FsEntry* e = g_fds[fd];
    if (!e || (dir ? e->d == nullptr : e->f == nullptr)) return nullptr;
    g_fds[fd] = nullptr;
    return e;
}

/* ---- PORT_FS_PREFETCH: warm the host file cache ahead of the game's reads ----
 * Fall of Man's level code reads some streamed data with a plain synchronous
 * cellFsRead on the main game thread (level71: one read every 2-4 s, each
 * blocking the frame 53-66 ms on a 60 fps run). The read itself is an fread
 * straight from disk: the first touch of that part of the file is a real disk
 * read, and the frame waits for it. On the PS3 the same data came off a drive
 * the game had already been streaming ahead from.
 *
 * Two background warmers, both read-only and both only touching the OS file
 * cache (the bytes are read into a scratch buffer and dropped -- nothing the
 * game sees changes, no guest memory is written, and a warm that is late or
 * fails costs nothing but the disk time):
 *  - open: a read-only file of at most PORT_FS_PREFETCH_MB (default 128) is
 *    read through once in the background when the game opens it (the per-level
 *    sound / dialogue stream files are 5-17 MB). Not the 6.5 GB game.psarc or
 *    the big movies.
 *  - read-ahead: on a bigger file, a read that continues where the previous one
 *    ended warms the next 4 MB (never the same range twice).
 * The warmer never competes with the game for the disk: it runs at Windows
 * background priority (low I/O and CPU priority), reads 256 KB at a time, and
 * before each piece waits while a game read is in progress or ended less than
 * 3 ms ago.
 * PORT_FS_PREFETCH=0 = off (reads exactly as before). */
static int fs_prefetch_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PORT_FS_PREFETCH"); on = (e && *e) ? (atoi(e) > 0) : 1; }
    return on;
}
static uint64_t fs_prefetch_cap(void)
{
    static long long mb = -1;
    if (mb < 0) { const char* e = getenv("PORT_FS_PREFETCH_MB"); long long v = (e && *e) ? atoll(e) : 128;
                  mb = v < 1 ? 1 : v > 1024 ? 1024 : v; }
    return (uint64_t)mb << 20;
}
struct FsWarmJob { std::string path; uint64_t off, len; };
static std::mutex s_warm_mu;
static std::condition_variable s_warm_cv;
static std::deque<FsWarmJob> s_warm_q;
static std::atomic<uint64_t> s_warm_bytes{0}, s_warm_files{0};
/* the game's own reads: in flight now, and when the last one ended (steady ns) */
static std::atomic<int> s_game_reads{0};
static std::atomic<long long> s_game_read_end{0};
static long long fs_now_ns(void)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void fs_warm_yield(void)
{
    for (int i = 0; i < 500; i++) {   /* give up waiting after ~1 s of solid game reads */
        if (s_game_reads.load(std::memory_order_relaxed) == 0 &&
            fs_now_ns() - s_game_read_end.load(std::memory_order_relaxed) > 3000000) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
static void fs_warm_thread(void)
{
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);   /* low I/O + CPU priority */
#endif
    const size_t CH = 256u << 10;
    char* buf = (char*)malloc(CH);
    if (!buf) return;
    for (;;) {
        FsWarmJob j;
        { std::unique_lock<std::mutex> g(s_warm_mu);
          s_warm_cv.wait(g, [] { return !s_warm_q.empty(); });
          j = std::move(s_warm_q.front()); s_warm_q.pop_front(); }
        FILE* f = fopen(j.path.c_str(), "rb");
        if (!f) continue;
        if (j.off && FS_SEEK64(f, j.off, SEEK_SET) != 0) { fclose(f); continue; }
        setvbuf(f, nullptr, _IONBF, 0);
        uint64_t left = j.len;
        while (left) {
            fs_warm_yield();
            const size_t want = left < CH ? (size_t)left : CH;
            const size_t n = fread(buf, 1, want, f);
            s_warm_bytes.fetch_add(n, std::memory_order_relaxed);
            if (n < want) break;
            left -= n;
        }
        fclose(f);
    }
}
static void fs_warm_push(const char* hpath, uint64_t off, uint64_t len)
{
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread(fs_warm_thread).detach();
        const char* hl = getenv("PORT_HITCH_LOG");
        if (hl && *hl && *hl != '0') fprintf(stderr, "[fs] prefetch on (PORT_FS_PREFETCH=1): read-only files up to %llu MB are read ahead into the OS file cache in the background%c",
                (unsigned long long)(fs_prefetch_cap() >> 20), 10);
    });
    std::lock_guard<std::mutex> g(s_warm_mu);
    if (s_warm_q.size() >= 64) return;   /* far behind: the disk is busy anyway */
    for (const FsWarmJob& q : s_warm_q) if (q.path == hpath && q.off == off) return;
    s_warm_q.push_back(FsWarmJob{ hpath, off, len });
    s_warm_cv.notify_one();
}
/* At open: a small enough read-only file is warmed whole, at most once a minute. */
static void fs_warm_on_open(const char* hpath, FILE* f, uint64_t* size_out)
{
    *size_out = 0;
    const int64_t here = FS_TELL64(f);
    if (FS_SEEK64(f, 0, SEEK_END) != 0) return;
    const int64_t sz = FS_TELL64(f);
    FS_SEEK64(f, here < 0 ? 0 : here, SEEK_SET);
    if (sz <= 0) return;
    *size_out = (uint64_t)sz;
    if ((uint64_t)sz > fs_prefetch_cap() || sz < (64 << 10)) return;
    static std::mutex mu; static std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> recent;
    const auto now = std::chrono::steady_clock::now();
    { std::lock_guard<std::mutex> g(mu);
      while (!recent.empty() && now - recent.front().second > std::chrono::seconds(60)) recent.pop_front();
      for (auto& r : recent) if (r.first == hpath) return;
      recent.emplace_back(hpath, now); }
    s_warm_files.fetch_add(1, std::memory_order_relaxed);
    fs_warm_push(hpath, 0, (uint64_t)sz);
}

/* PORT_HITCH_LOG: the slowest cellFsRead of the calling thread since the last
 * take (project/stubs.cpp names it on a "[hitch] frame" line). */
struct FsSlowRead { double ms, lock_ms, fault_ms, io_ms; uint64_t off, len, got; uint32_t lr; int warm_q; char path[160]; };
static thread_local FsSlowRead t_fs_slow;
extern "C" int ppu_fs_take_slow_read(char* buf, int cap, double min_ms)
{
    FsSlowRead r = t_fs_slow;
    t_fs_slow.ms = 0;
    if (cap <= 0) return 0;
    buf[0] = 0;
    if (r.ms < min_ms) return 0;
    const char* p = r.path; const size_t pl = strlen(p);
    if (pl > 72) p += pl - 72;   /* the file name end is what matters */
    snprintf(buf, (size_t)cap, "slowest read %.1f ms (file lock %.1f, memory commit %.1f, read from disk/cache %.1f%s): %s%s at 0x%llX, %llu KB asked, %llu KB read, caller 0x%08X",
             r.ms, r.lock_ms, r.fault_ms, r.io_ms, r.warm_q ? ", prefetch busy" : "",
             p != r.path ? "..." : "", p, (unsigned long long)r.off, (unsigned long long)(r.len >> 10),
             (unsigned long long)(r.got >> 10), r.lr);
    return 1;
}
static int fs_hitch_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PORT_HITCH_LOG"); on = (e && atoi(e) > 0) ? 1 : 0; }
    return on;
}

/* ---- handlers ---- */
static void cellFsOpen(ppu_context* ctx)
{
    char gpath[1024], hpath[1100];
    guest_strcpy(gpath, (uint32_t)ctx->gpr[3], sizeof gpath);
    uint32_t flags  = (uint32_t)ctx->gpr[4];
    uint32_t fd_ptr = (uint32_t)ctx->gpr[5];
    /* only a plain read-only open may be served by a mods override: the game's
     * own copies (disc -> /dev_hdd0 data install) must land in the real file */
    const bool read_only = (flags & 0x3) == CELL_FS_O_RDONLY &&
        !(flags & (CELL_FS_O_CREAT | CELL_FS_O_EXCL | CELL_FS_O_TRUNC | CELL_FS_O_APPEND));
    host_path(hpath, sizeof hpath, gpath, read_only);

    /* NPDRM: see the note in sys_fs.c -- an EDAT is decrypted once into a cache
     * file and that is opened in its place. */
    { char dec_path[1200];
      const char* use = edat_resolve(hpath, dec_path, sizeof dec_path);
      if (use != hpath) snprintf(hpath, sizeof hpath, "%s", use); }

    /* fopen() mode strings can't express the PS3/POSIX open semantics (e.g.
     * O_WRONLY without create+truncate, or O_CREAT without O_TRUNC), so build
     * real open() flags from the access mode (low 2 bits) + the modifiers, then
     * wrap the fd in a FILE* with fdopen() (which neither creates nor truncates
     * -- that was already decided by open()). */
    int acc = flags & 0x3;
    int oflags = (acc == CELL_FS_O_RDWR)   ? O_RDWR
               : (acc == CELL_FS_O_WRONLY) ? O_WRONLY : O_RDONLY;
    if (flags & CELL_FS_O_CREAT)  oflags |= O_CREAT;
    if (flags & CELL_FS_O_TRUNC)  oflags |= O_TRUNC;
    if (flags & CELL_FS_O_APPEND) oflags |= O_APPEND;

    /* A bare device root ("/dev_bdvd") resolves to a DIRECTORY, and open() on a
     * directory fails on Windows. Real cellFsOpen answers EISDIR there, and a
     * title reads that as "the medium is mounted" -- YDKJ probes the disc this
     * way before loading its Scaleform UI and FMOD banks, so the ENOENT it got
     * instead read as "no disc" and it drew nothing but a clear colour.
     * S_IFMT/S_IFDIR rather than S_ISDIR: MSVC's CRT does not define the macro. */
    {
        struct stat _dst;
        if (stat(hpath, &_dst) == 0 && (_dst.st_mode & S_IFMT) == S_IFDIR) {
            ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EISDIR;
            return;
        }
    }
    int hfd = open(hpath, oflags | O_BINARY, 0666);
    /* PC port: speech the disc has no copy of in the system language -> the
     * English file (libs/system/lang_fallback.h). */
    if (hfd < 0 && acc == CELL_FS_O_RDONLY && !(flags & (CELL_FS_O_CREAT | CELL_FS_O_TRUNC)) &&
        lf_voice_policy(lf_system_language()) == 1 && lf_guest_path_ok(gpath)) {
        char alt[sizeof hpath];
        for (int i = 0; hfd < 0 && lf_voice_candidate(hpath, i, alt, sizeof alt); i++) {
            hfd = open(alt, oflags | O_BINARY, 0666);
            if (hfd >= 0) {
                static std::atomic<int> said{0};
                if (!said.fetch_add(1)) fprintf(stderr, "[lang] %s is not on the disc, using %s (PS3_LANG_VOICE_FALLBACK=0 off)\n",
                                                hpath, alt);
                snprintf(hpath, sizeof hpath, "%s", alt);
            }
        }
    }
    if (hfd < 0) {
        fprintf(stderr, "[fs] open FAIL '%s' -> '%s' (flags=0x%X)\n", gpath, hpath, flags);
        ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_ENOENT; return;
    }
    const char* fmode = (acc == CELL_FS_O_RDWR)
                        ? ((flags & CELL_FS_O_APPEND) ? "ab+" : "rb+")
                        : (acc == CELL_FS_O_WRONLY)
                          ? ((flags & CELL_FS_O_APPEND) ? "ab" : "wb")
                          : "rb";
    FILE* f = fdopen(hfd, fmode);
    if (!f) {
        close(hfd);
        ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return;
    }
    /* PORT_FS_PREFETCH: warm a small read-only file now; a big one gets read-ahead */
    uint64_t warm_size = 0;
    const bool warm = acc == CELL_FS_O_RDONLY && read_only && fs_prefetch_on();
    if (warm) fs_warm_on_open(hpath, f, &warm_size);
    int fd = fd_alloc_file(f, gpath);
    if (fd < 0) { fclose(f); ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return; }
    if (warm && warm_size > fs_prefetch_cap()) {
        FsRef wr(fd, false);
        if (wr) { wr->warm_host = strdup(hpath); wr->warm_size = warm_size; }
    }
    if (fd_ptr) vm_write32(fd_ptr, (uint32_t)fd);
    /* FS_CALLER=1: name the guest function that opened each file. A title whose
     * streaming layer opens a file and never reads it (You Don't Know Jack's
     * movies) is diagnosed from the opener: its sibling read path is the one
     * that is not running. */
    { char who[64] = "?";
      if (FS_DBG_ENV("FS_CALLER")) { ppu_guest_caller(who, sizeof who);
          fprintf(stderr, "[fs] open '%s' -> fd %d  (opened by %s)\n", gpath, fd, who);
          /* FS_STACK=<substr>: every open funnels through one guest wrapper, so
           * one caller level says nothing about WHICH subsystem wanted the file.
           * Dump the guest call chain for the opens that matter. */
          { const char* want = FS_DBG_ENV("FS_STACK");
            if (want && *want && strstr(gpath, want)) ydkj_host_bt("fs-open");
          } }
      else if (FS_DBG_ENV("PS3_FSLOG")) fprintf(stderr, "[fs] open '%s' -> fd %d\n", gpath, fd); }
    if (FS_DBG_ENV("PS3_FSLOG_BT") && strstr(gpath, ".usm")) {
        /* Resolve to GUEST functions (raw host RVAs are useless here): this tells us
         * which criMv/criFs function opened the movie, so the reader-attach path
         * (stream+0x10, never wired => movie opened but never read) can be found. */
        fprintf(stderr,"[USMBT] open '%s' -> fd %d\n", gpath, fd); fflush(stderr);
        ydkj_host_bt("usm-open");
    }
    ctx->gpr[3] = CELL_OK;
}

/* cellFsSdataOpen(path, flags, fd*, arg*, size): opens a PS3 SDATA/EDAT
 * encrypted-data file and returns an fd whose reads yield the DECRYPTED
 * plaintext. LBP 1.30 stores its SPU job code modules inside patch.sdat (an
 * FSHb container, zlib-compressed C0DEC0DE modules) and opens it via this call;
 * leaving it faked (default CELL_OK, no handle) meant the container was never
 * read -> zero job modules loaded -> every SPU physics job dispatched into an
 * empty code buffer -> the loading freeze.
 *
 * Our run env's PS3_HDD0_ROOT (RPCS3 dev_hdd0) already holds patch.sdat in
 * DECRYPTED form (magic "FSHb", not "NPD"), so we just open it read-only --
 * no EDAT decryption needed. (A title supplying a still-encrypted NPD .sdat
 * would need the SDATA block cipher; not required here.) The license `arg`
 * (gpr[6]) and its size (gpr[7]) are ignored. */
static void cellFsSdataOpen(ppu_context* ctx)
{
    char gpath[1024], hpath[1100];
    guest_strcpy(gpath, (uint32_t)ctx->gpr[3], sizeof gpath);
    uint32_t fd_ptr = (uint32_t)ctx->gpr[5];
    host_path(hpath, sizeof hpath, gpath, true);   /* opened O_RDONLY below */

    /* Same NPDRM step cellFsOpen does: an encrypted container is decrypted once
     * into a cache file and that is opened in its place. This used to be a
     * second, weaker decryptor local to this function (sdata_decrypt below),
     * which handled the self-keyed SDATA form only and refused every real EDAT
     * -- so a title whose data file was EDAT rather than SDATA got "success
     * without a handle" here while the very same file opened fine through
     * cellFsOpen. One decryptor, reached from both doors. */
    { char dec_path[1200];
      const char* use = edat_resolve(hpath, dec_path, sizeof dec_path);
      if (use != hpath) snprintf(hpath, sizeof hpath, "%s", use); }

    int hfd = open(hpath, O_RDONLY | O_BINARY, 0666);
    if (hfd < 0) {
        fprintf(stderr, "[fs] SdataOpen FAIL '%s' -> '%s'\n", gpath, hpath);
        ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_ENOENT; return;
    }
    FILE* f = fdopen(hfd, "rb");
    if (!f) { close(hfd); ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return; }
    /* If the file IS still NPD-encrypted, we can't serve it plaintext here --
     * warn loudly rather than hand back ciphertext the title will choke on.
     * Use portable fread/fseek (POSIX read()/ssize_t aren't available under the
     * exe's compiler). */
    unsigned char magic[4] = {0};
    size_t got = fread(magic, 1, 4, f);
    fseek(f, 0, SEEK_SET);
    if (got == 4 && magic[0]=='N' && magic[1]=='P' && magic[2]=='D') {
        /* NPD-encrypted SDATA: decrypt it in full and serve the plaintext from
         * an anonymous tmpfile so the title's reads see the real container. */
        fseek(f, 0, SEEK_END); long enc_sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t* enc = (enc_sz > 0) ? (uint8_t*)malloc((size_t)enc_sz) : nullptr;
        size_t rd = enc ? fread(enc, 1, (size_t)enc_sz, f) : 0;
        fclose(f);
        size_t dec_sz = 0;
        uint8_t* dec = (enc && rd == (size_t)enc_sz) ? sdata_decrypt(enc, rd, &dec_sz) : nullptr;
        free(enc);
        if (!dec) {
            fprintf(stderr, "[fs] SdataOpen '%s' NPD decrypt FAILED (unsupported "
                    "EDAT/needs license); returning success without a handle\n", gpath);
            ctx->gpr[3] = CELL_OK; return;   /* don't feed the title ciphertext */
        }
        char dmagic[4] = {0};
        if (dec_sz >= 4) memcpy(dmagic, dec, 4);
        FILE* tf = tmpfile();
        if (!tf || fwrite(dec, 1, dec_sz, tf) != dec_sz) {
            if (tf) fclose(tf); free(dec);
            ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return;
        }
        free(dec);
        rewind(tf);
        int fd = fd_alloc_file(tf, gpath);
        if (fd < 0) { fclose(tf); ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return; }
        if (fd_ptr) vm_write32(fd_ptr, (uint32_t)fd);
        fprintf(stderr, "[fs] SdataOpen '%s' -> fd %d (NPD decrypted, 0x%zX bytes, magic '%c%c%c%c')\n",
                gpath, fd, dec_sz,
                dmagic[0]?dmagic[0]:'?', dmagic[1]?dmagic[1]:'?',
                dmagic[2]?dmagic[2]:'?', dmagic[3]?dmagic[3]:'?');
        ctx->gpr[3] = CELL_OK;
        return;
    }
    int fd = fd_alloc_file(f, gpath);
    if (fd < 0) { fclose(f); ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return; }
    if (fd_ptr) vm_write32(fd_ptr, (uint32_t)fd);
    fprintf(stderr, "[fs] SdataOpen '%s' -> fd %d (magic %c%c%c%c)\n", gpath, fd,
            magic[0]?magic[0]:'?', magic[1]?magic[1]:'?', magic[2]?magic[2]:'?', magic[3]?magic[3]:'?');
    ctx->gpr[3] = CELL_OK;
}

static void cellFsClose(ppu_context* ctx)
{
    int fd = (int)(uint32_t)ctx->gpr[3];
    if (FS_DBG_ENV("FS_CALLER")) { char w[64]="?"; ppu_guest_caller(w,sizeof w);
        fprintf(stderr, "[fs] close fd=%d  (by %s)\n", fd, w); }
    FsEntry* e = fd_unlink(fd, false);
    if (!e) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    if (e->usm && FS_DBG_ENV("PS3_FSLOG_READS")) fprintf(stderr, "[USMRD] CLOSE usm fd=%d\n", fd);
    fs_entry_put(e);   /* fclose now, or when the last in-flight op on it ends */
    ctx->gpr[3] = CELL_OK;
}

/* Pre-fault a guest range so the kernel can write into it.
 *
 * The flat VM is MEM_RESERVEd and each page is committed on FIRST ACCESS by a
 * vectored exception handler. That covers CPU access from lifted code, but
 * fread/fwrite move data through the kernel, and a kernel write to a reserved
 * page does not raise a user-mode exception -- the I/O just fails, returning 0
 * with ferror set. Twisted Metal hit this on every read whose destination the
 * guest had not touched yet: read 1 of a file succeeded, read 2 into a fresh
 * page came back n=0 eof=0 err=1, and the title logged its own
 * "Short read ... Possible reasons include disc eject" and gave up.
 *
 * Touch each page read-then-write so the fault happens here, in user mode,
 * where the handler can commit it. Read-then-write rather than a plain store so
 * nothing already in the buffer is disturbed. */
static inline void fs_prefault(uint32_t buf, uint64_t len)
{
    if (!vm_base || !len) return;
    volatile uint8_t* p = (volatile uint8_t*)(vm_base + buf);
    for (uint64_t o = 0; o < len; o += 0x1000) p[o] = p[o];
    p[len - 1] = p[len - 1];
}

static void cellFsRead(ppu_context* ctx)
{
    int fd          = (int)(uint32_t)ctx->gpr[3];
    uint32_t buf    = (uint32_t)ctx->gpr[4];
    uint64_t nbytes = ctx->gpr[5];
    uint32_t nread_ptr = (uint32_t)ctx->gpr[6];
    const bool hl = fs_hitch_on();
    const auto lk0 = hl ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    FsRef ref(fd, false);
    if (!ref) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    FILE* const f = ref->f;
    uint64_t raw_nbytes = ctx->gpr[5];
    long fpos_before = ftell(f);
    if (ppu_vm_size && (uint64_t)buf + nbytes > ppu_vm_size) nbytes = ppu_vm_size - buf;
    const bool ra = ref->warm_host != nullptr;
    const int64_t pos64 = (hl || ra) ? FS_TELL64(f) : 0;
    const auto rt0 = hl ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    fs_prefault(buf, nbytes);
    const auto rt1 = hl ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    s_game_reads.fetch_add(1, std::memory_order_relaxed);
    size_t n = fread(vm_base + buf, 1, (size_t)nbytes, f);   /* raw bytes, no swap */
    s_game_reads.fetch_sub(1, std::memory_order_relaxed);
    s_game_read_end.store(fs_now_ns(), std::memory_order_relaxed);
    if (hl) {
        typedef std::chrono::duration<double, std::milli> Ms;
        const auto rt2 = std::chrono::steady_clock::now();
        const double ms = Ms(rt2 - lk0).count();
        if (ms > t_fs_slow.ms) {
            t_fs_slow.ms = ms; t_fs_slow.lock_ms = Ms(rt0 - lk0).count(); t_fs_slow.fault_ms = Ms(rt1 - rt0).count();
            t_fs_slow.io_ms = Ms(rt2 - rt1).count();
            { std::lock_guard<std::mutex> g(s_warm_mu); t_fs_slow.warm_q = !s_warm_q.empty(); }
            t_fs_slow.off = (uint64_t)pos64; t_fs_slow.len = nbytes; t_fs_slow.got = n;
            t_fs_slow.lr = (uint32_t)ctx->lr;
            snprintf(t_fs_slow.path, sizeof t_fs_slow.path, "%s", ref->path);
        }
    }
    /* PORT_FS_PREFETCH read-ahead: a read that continues the previous one warms the next 4 MB */
    if (ra && n && pos64 >= 0) {
        const uint64_t end = (uint64_t)pos64 + n;
        const uint64_t prev = ref->warm_next.exchange(end, std::memory_order_relaxed);
        if (prev == (uint64_t)pos64 && end < ref->warm_size) {
            const uint64_t AHEAD = 4ull << 20;
            uint64_t from = ref->warm_end.load(std::memory_order_relaxed);
            if (from < end) from = end;
            if (from < end + AHEAD / 2) {   /* less than half the window left: top it up */
                uint64_t to = end + AHEAD; if (to > ref->warm_size) to = ref->warm_size;
                if (to > from) { ref->warm_end.store(to, std::memory_order_relaxed); fs_warm_push(ref->warm_host, from, to - from); }
            }
        }
    }
    /* PS3_FSLOG_EOF=<fd>,<bytes>: report end-of-file past <bytes> on one descriptor.
     * The intro cinematic is 28 seconds and this port renders it at a few frames
     * a second, so it cannot be watched to its end -- truncating the stream makes
     * the demuxer see EOF and the movie finish, which is what advances the title
     * to whatever follows the intro. Deliberately a testing knob, not a fix. */
    { static int efd = -2; static long elim = 0;
      if (efd == -2) { const char* e = FS_DBG_ENV("PS3_FSLOG_EOF");
          if (e) { efd = atoi(e); const char* c = strchr(e, 44); elim = c ? atol(c + 1) : 0; }
          else efd = -1; }
      if (efd >= 0 && fd == efd && elim > 0 && fpos_before >= elim) {
          static int once = 0;
          if (!once++) fprintf(stderr, "[fs] PS3_FSLOG_EOF: fd=%d truncated at %ld bytes\n", fd, elim);
          n = 0;
      } }
    if (ref->usm && FS_DBG_ENV("PS3_FSLOG_READS")) fprintf(stderr, "[USMRD] READ usm fd=%d nbytes=%llu -> %zu magic=%02X%02X%02X%02X pos=%ld lr=0x%08X\n", fd, (unsigned long long)nbytes, n, vm_base[buf], vm_base[buf+1], vm_base[buf+2], vm_base[buf+3], fpos_before, (uint32_t)ctx->lr);
    /* PS3_FSLOG_READS=<fd>: log every read on one descriptor. PS3_FSLOG caps at 20
     * lines and they are all spent before a movie ever opens, so it cannot
     * answer "is the streamer reading the .avi". */
    { static int wfd = -2;
      if (wfd == -2) { const char* e = FS_DBG_ENV("PS3_FSLOG_READS"); wfd = e ? atoi(e) : -1; }
      if (wfd >= 0 && fd == wfd)
          fprintf(stderr, "[fsread] fd=%d want=%llu got=%zu pos=%ld\n",
                  fd, (unsigned long long)nbytes, n, fpos_before); }
    if (FS_DBG_ENV("PS3_FSLOG")) { static int _fd=0; if(PS3_LOG_FIRST(_fd, 20)) fprintf(stderr,"[FSDBG] fd=%d raw_nbytes=0x%llX clamped=0x%llX buf=0x%08X fpos_before=%ld n=%zu eof=%d err=%d\n", fd,(unsigned long long)raw_nbytes,(unsigned long long)nbytes,buf,fpos_before,n,feof(f),ferror(f)); }
#ifdef _WIN32
    if (FS_DBG_ENV("PS3_FSLOG") && buf==0 && raw_nbytes>0x10000) { static int _b=0; if(_b++<2){ void* fr[30]; unsigned short nn=RtlCaptureStackBackTrace(0,30,fr,0); uintptr_t mb=(uintptr_t)GetModuleHandleA(0); fprintf(stderr,"[FSBT] null-buf read caller rvas:"); for(unsigned short i=0;i<nn&&i<16;i++) fprintf(stderr," %llX",(unsigned long long)((uintptr_t)fr[i]-mb)); fprintf(stderr,"\n"); } }
#endif
    /* Per-fd totals, not just the first 50 lines. The flat cap made "this file is
     * opened and never read" unfalsifiable: reads on a later-opened fd fall off
     * the end of the log and look identical to reads that never happen.
     * FS_READ_ALL=1 logs every read; PS3_FSLOG=1 adds a per-fd first-read line
     * plus a periodic summary, enough to tell the two apart (off by default;
     * the first 50 reads only with PORT_DIAG=1). */
    if (ps3_diag_enabled() || FS_DBG_ENV("PS3_FSLOG") || FS_DBG_ENV("FS_READ_ALL")) { static uint64_t tot=0; static int _n=0;
      static uint64_t per_fd[64]; static uint32_t cnt_fd[64];
      tot+=n;
      if (fd>=0 && fd<64) { per_fd[fd]+=n; cnt_fd[fd]++; }
      const int fs_sum = (FS_DBG_ENV("PS3_FSLOG") || FS_DBG_ENV("FS_READ_ALL")) ? 1 : 0;
      int first_for_fd = fs_sum && (fd>=0 && fd<64 && cnt_fd[fd]==1);
      if(PS3_LOG_FIRST(_n, 50) || first_for_fd || FS_DBG_ENV("FS_READ_ALL"))
        fprintf(stderr,"[fs] read fd=%d nbytes=%llu -> %zu (magic=%02X%02X%02X%02X, total=%llu)%s\n",
                fd,(unsigned long long)nbytes,n,vm_base[buf],vm_base[buf+1],vm_base[buf+2],vm_base[buf+3],
                (unsigned long long)tot, first_for_fd?"  <= FIRST READ ON THIS FD":"");
      if (FS_DBG_ENV("FS_READ_PATH") && ref->path[0])
          fprintf(stderr, "        from %s\n", ref->path);
      if (fs_sum && (_n % 2000)==0) { fprintf(stderr,"[fs] read summary after %d reads:",_n);
          for (int i=0;i<64;i++) if (cnt_fd[i]) fprintf(stderr," fd%d=%ux/%lluB",i,cnt_fd[i],(unsigned long long)per_fd[i]);
          fprintf(stderr,"\n"); } }
    if (FS_DBG_ENV("PS3_FSLOG_TOC") && nbytes >= 50000) {  /* data.toc read -> who parses it? */
        fprintf(stderr, "[TOC] data.toc read into buf=0x%08X n=%zu; lr=0x%08llX; guest-stack RAs:\n", buf, n, (unsigned long long)ctx->lr);
        uint32_t sp = (uint32_t)ctx->gpr[1];
        for (uint32_t i = 0; i < 128 && sp + i*4 + 4 <= ppu_vm_size; i++) {
            uint32_t a = sp + i*4; uint32_t w = (vm_base[a]<<24)|(vm_base[a+1]<<16)|(vm_base[a+2]<<8)|vm_base[a+3];
            if (w >= 0x10000u && w < 0x600000u) fprintf(stderr, "[TOC]   ra 0x%08X (@sp+0x%X)\n", w, i*4);
        }
    }
    if (nread_ptr) vm_write64(nread_ptr, n);
    ctx->gpr[3] = CELL_OK;
}

static void cellFsWrite(ppu_context* ctx)
{
    int fd          = (int)(uint32_t)ctx->gpr[3];
    uint32_t buf    = (uint32_t)ctx->gpr[4];
    uint64_t nbytes = ctx->gpr[5];
    uint32_t nwr_ptr = (uint32_t)ctx->gpr[6];
    FsRef ref(fd, false);
    if (!ref) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    fs_prefault(buf, nbytes);   /* kernel READS the buffer; same reserved-page trap */
    size_t n = fwrite(vm_base + buf, 1, (size_t)nbytes, ref->f);
    /* DIAGNOSTIC (PS3_FSLOG_BT=1): dump the guest back-chain when the game logs the
     * render-config failure, to locate setScreenRenderTargetInternal & the config obj. */
    if (FS_DBG_ENV("PS3_FSLOG_BT") && buf && nbytes > 0 && nbytes < 4096 && vm_base) {
        char tmp[256]; uint32_t nn = (uint32_t)(nbytes < 255 ? nbytes : 255);
        memcpy(tmp, vm_base + buf, nn); tmp[nn] = 0;
        if (strstr(tmp,"config") || strstr(tmp,"Config") || strstr(tmp,"Mystery") ||
            strstr(tmp,"downsample") || strstr(tmp,"RenderTarget")) {
            uint32_t sp = (uint32_t)ctx->gpr[1];
            fprintf(stderr, "[cfgbt] write \"%.60s\" lr=0x%08X sp=0x%08X\n", tmp, (uint32_t)ctx->lr, sp);
            for (int i = 0; i < 24 && sp && sp < 0x10000000u; i++) {
                uint32_t nsp; memcpy(&nsp, vm_base + sp, 4);
                nsp = ((nsp>>24)&0xFF)|((nsp>>8)&0xFF00)|((nsp<<8)&0xFF0000)|((nsp<<24)&0xFF000000);
                if (nsp <= sp || nsp >= 0x10000000u) break;
                uint32_t lr; memcpy(&lr, vm_base + nsp + 0x10, 4);
                lr = ((lr>>24)&0xFF)|((lr>>8)&0xFF00)|((lr<<8)&0xFF0000)|((lr<<24)&0xFF000000);
                fprintf(stderr, "[cfgbt]   #%d lr=0x%08X\n", i, lr);
                sp = nsp;
            }
            fflush(stderr);
        }
    }
    if (nwr_ptr) vm_write64(nwr_ptr, n);
    ctx->gpr[3] = CELL_OK;
}

/* cellFsFGetBlockSize(int fd, u64* sector_size, u64* block_size)
 * cellFsGetBlockSize(const char* path, u64* sector_size, u64* block_size)
 *
 * Titles ask the filesystem what granularity it wants and then size and ALIGN
 * their reads to the answer. Left unregistered, the call fell through to the
 * unresolved-NID path: the out-params were never written, so the title read
 * whatever was already in them.
 *
 * The Orange Box's chooser does exactly this. With no answer it re-seeks to
 * offset 0 and re-reads the same 64 KB of APP_CHOOSER.GRP forever -- 241,997
 * reads and 15.86 GB of I/O against a 4 MB file in one run -- because the
 * offset arithmetic it derives from the block size collapses to zero.
 *
 * Both out-params are u64 and big-endian, so they go through vm_write64.
 * PS3_FS_BLOCK_SIZE overrides the value for a title that wants a different
 * granularity. */
static void fs_report_block_size(ppu_context* ctx, uint32_t sec_ptr, uint32_t blk_ptr)
{
    static uint64_t bs = 0;
    if (!bs) {
        const char* e = getenv("PS3_FS_BLOCK_SIZE");
        bs = (e && *e) ? (uint64_t)strtoull(e, nullptr, 0) : 4096ull;
        if (!bs) bs = 4096ull;
    }
    if (sec_ptr) vm_write64(sec_ptr, bs);
    if (blk_ptr) vm_write64(blk_ptr, bs);
    ctx->gpr[3] = CELL_OK;
}

static void cellFsFGetBlockSize(ppu_context* ctx)
{
    int fd = (int)(uint32_t)ctx->gpr[3];
    FsRef ref(fd, false);
    if (!ref) {
        ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF;
        return;
    }
    fs_report_block_size(ctx, (uint32_t)ctx->gpr[4], (uint32_t)ctx->gpr[5]);
}

static void cellFsGetBlockSize(ppu_context* ctx)
{
    /* Path variant: the answer does not depend on the file, only the device,
     * and every mount we serve is backed by the same host filesystem. */
    fs_report_block_size(ctx, (uint32_t)ctx->gpr[4], (uint32_t)ctx->gpr[5]);
}

static void cellFsLseek(ppu_context* ctx)
{
    int fd        = (int)(uint32_t)ctx->gpr[3];
    int64_t off   = (int64_t)ctx->gpr[4];
    uint32_t wh   = (uint32_t)ctx->gpr[5];
    uint32_t pos_ptr = (uint32_t)ctx->gpr[6];
    FsRef ref(fd, false);
    if (!ref) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    if (FS_DBG_ENV("FS_CALLER")) { char w[64]="?"; ppu_guest_caller(w,sizeof w);
        fprintf(stderr, "[fs] lseek fd=%d off=%lld whence=%u  (by %s)\n", fd, (long long)off, wh, w); }
    int worigin = (wh == CELL_FS_SEEK_END) ? SEEK_END : (wh == CELL_FS_SEEK_CUR) ? SEEK_CUR : SEEK_SET;
    FS_SEEK64(ref->f, off, worigin);
    int64_t p = FS_TELL64(ref->f);
    if (pos_ptr) vm_write64(pos_ptr, (uint64_t)p);
    ctx->gpr[3] = CELL_OK;
}

/* CellFsStat is 0x34 (52) bytes, 4-byte aligned -- the s64/u64 members are
 * be_t<...,4> so there is NO 4-byte pad after gid (verified vs RPCS3:
 * CHECK_SIZE_ALIGN(CellFsStat, 52, 4)). Laying it out 8-byte-aligned (0x38,
 * pad@0x0C) shifts size/blksize +4 and overruns the struct by 4 bytes -- games
 * that embed a CellFsStat inside a larger object (e.g. Dantelion's
 * DLFileDeviceStream, stat@obj+0xD8) then have the trailing blksize clobber the
 * field right after the stat (the fd at obj+0x10c), which later fails lseek.
 * Layout: mode@0 uid@4 gid@8 atime@0x0C mtime@0x14 ctime@0x1C size@0x24 blksize@0x2C. */
static void write_stat(uint32_t sb, uint32_t mode, uint64_t size)
{
    vm_write32(sb + 0x00, mode);
    vm_write32(sb + 0x04, 0);            /* uid */
    vm_write32(sb + 0x08, 0);            /* gid */
    vm_write64(sb + 0x0C, 0);            /* atime */
    vm_write64(sb + 0x14, 0);            /* mtime */
    vm_write64(sb + 0x1C, 0);            /* ctime */
    vm_write64(sb + 0x24, size);         /* size */
    vm_write64(sb + 0x2C, 0x200);        /* blksize */
}

static void cellFsStat(ppu_context* ctx)
{
    char gpath[1024], hpath[1100];
    guest_strcpy(gpath, (uint32_t)ctx->gpr[3], sizeof gpath);
    uint32_t sb = (uint32_t)ctx->gpr[4];
    host_path(hpath, sizeof hpath, gpath, true);
    fs_stat64_t st;
    if (FS_STAT64(hpath, &st) != 0) {
        if (FS_DBG_ENV("PS3_FSLOG")) fprintf(stderr, "[fs] stat '%s' -> ENOENT\n", gpath);
        ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_ENOENT; return;
    }
    if (FS_DBG_ENV("PS3_FSLOG")) fprintf(stderr, "[fs] stat '%s' -> OK (size=%lld)\n", gpath, (long long)st.st_size);
    uint32_t mode = (st.st_mode & S_IFDIR) ? (CELL_FS_S_IFDIR | 0x1FF)
                                           : (CELL_FS_S_IFREG | 0x1B6);
    if (sb) write_stat(sb, mode, (uint64_t)st.st_size);
    if (FS_DBG_ENV("PS3_FSLOG") && strstr(gpath,".toc")) fprintf(stderr,"[FSDBG] cellFsStat('%s') -> size=0x%llX\n",gpath,(unsigned long long)st.st_size);
    ctx->gpr[3] = CELL_OK;
}

static void cellFsFstat(ppu_context* ctx)
{
    int fd      = (int)(uint32_t)ctx->gpr[3];
    uint32_t sb = (uint32_t)ctx->gpr[4];
    FsRef ref(fd, false);
    if (!ref) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    if (FS_DBG_ENV("FS_CALLER")) { char w[64]="?"; ppu_guest_caller(w,sizeof w);
        fprintf(stderr, "[fs] fstat fd=%d  (by %s)\n", fd, w); }
    FILE* const f = ref->f;
    int64_t cur = FS_TELL64(f);
    FS_SEEK64(f, 0, SEEK_END);
    int64_t sz = FS_TELL64(f);
    FS_SEEK64(f, cur, SEEK_SET);
    /* FS_FSTAT_CAP=<bytes>: DIAGNOSTIC. Report a smaller size than the file
     * has. You Don't Know Jack reads a 100 KB archive whole but only probes
     * (open/fstat/close) its 500 KB and 2.4 MB ones; if that branch is driven
     * by the size it just asked for, capping it makes the title take the read
     * path. Answers whether the split is size-based -- nothing more. */
    { const char* cap = FS_DBG_ENV("FS_FSTAT_CAP");
      const char* only = FS_DBG_ENV("FS_FSTAT_CAP_PATH");
      if (cap && only && *only && !(ref->path[0] && strstr(ref->path, only))) cap = 0;
      if (cap) { long long c = strtoll(cap, 0, 0);
          if (c > 0 && sz > c) {
              fprintf(stderr, "[fs] fstat fd=%d size %lld -> capped %lld (FS_FSTAT_CAP)\n", fd, (long long)sz, c);
              sz = c; } } }
    if (sb) write_stat(sb, CELL_FS_S_IFREG | 0x1B6, (uint64_t)sz);
    if (FS_DBG_ENV("PS3_FSLOG")) { static int _n=0; if(PS3_LOG_FIRST(_n, 12)) fprintf(stderr,"[FSDBG] cellFsFstat(fd=%d) -> size=0x%llX\n",fd,(unsigned long long)sz); }
    ctx->gpr[3] = CELL_OK;
}

static void cellFsOpendir(ppu_context* ctx)
{
    char gpath[1024], hpath[1100];
    guest_strcpy(gpath, (uint32_t)ctx->gpr[3], sizeof gpath);
    uint32_t fd_ptr = (uint32_t)ctx->gpr[4];
    host_path(hpath, sizeof hpath, gpath, true);
    DIR* d = opendir(hpath);
    if (FS_DBG_ENV("PS3_FSLOG")) fprintf(stderr, "[fs] opendir '%s' -> %s\n", gpath, d ? "OK" : "ENOENT");
    if (!d) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_ENOENT; return; }
    int fd = fd_alloc_dir(d, hpath);
    if (fd < 0) { closedir(d); ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EIO; return; }
    if (fd_ptr) vm_write32(fd_ptr, (uint32_t)fd);
    ctx->gpr[3] = CELL_OK;
}

/* CellFsDirent: d_type(1) d_namlen(1) d_name[256]; total 0x102. */
static void cellFsReaddir(ppu_context* ctx)
{
    int fd          = (int)(uint32_t)ctx->gpr[3];
    uint32_t dirent = (uint32_t)ctx->gpr[4];
    uint32_t nread_ptr = (uint32_t)ctx->gpr[5];
    FsRef ref(fd, true);
    if (!ref) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    std::lock_guard<std::mutex> dl(ref->dir_mtx);
    struct dirent* e = readdir(ref->d);
    if (!e) { if (nread_ptr) vm_write64(nread_ptr, 0); ctx->gpr[3] = CELL_OK; return; }
    char full[1300]; struct stat st;
    snprintf(full, sizeof full, "%s/%s", ref->path, e->d_name);
    uint8_t type = (stat(full, &st) == 0 && (st.st_mode & S_IFDIR))
                   ? CELL_FS_TYPE_DIR : CELL_FS_TYPE_REG;
    size_t nl = strlen(e->d_name); if (nl > 255) nl = 255;
    vm_base[dirent + 0] = type;
    vm_base[dirent + 1] = (uint8_t)nl;
    for (size_t i = 0; i < nl; i++) vm_base[dirent + 2 + i] = (uint8_t)e->d_name[i];
    vm_base[dirent + 2 + nl] = 0;
    if (nread_ptr) vm_write64(nread_ptr, 0x102);
    ctx->gpr[3] = CELL_OK;
}

/* CellFsDirectoryEntry is a 52-byte stat followed by a 258-byte dirent,
 * rounded to four-byte alignment: 312 bytes. entries_size is bytes, while
 * data_count is a big-endian u32 count of complete entries. The stream is
 * shared with cellFsReaddir and cellFsClosedir. */
static void cellFsGetDirectoryEntries(ppu_context* ctx)
{
    const uint32_t fd = (uint32_t)ctx->gpr[3];
    const uint32_t entries = (uint32_t)ctx->gpr[4];
    const uint32_t bytes = (uint32_t)ctx->gpr[5];
    const uint32_t count_ptr = (uint32_t)ctx->gpr[6];
    const uint64_t limit = ppu_vm_size ? ppu_vm_size : 0x100000000ull;
    if (!entries || !count_ptr || uint64_t(entries) + bytes > limit ||
        uint64_t(count_ptr) + 4 > limit) {
        ctx->gpr[3] = 0x8001000Du; // CELL_EFAULT
        return;
    }
    FsRef ref(fd < 3 ? -1 : (int)fd, true);
    if (!ref) {
        ctx->gpr[3] = 0x8001002Au; // CELL_EBADF
        return;
    }
    std::lock_guard<std::mutex> dl(ref->dir_mtx);
    uint32_t count = 0;
    ctx->gpr[3] = CELL_OK;
    for (; count < bytes / 312; ++count) {
        errno = 0;
        struct dirent* entry = readdir(ref->d);
        if (!entry) {
            if (errno) ctx->gpr[3] = 0x8001002Bu; // CELL_EIO
            break;
        }
        char path[1300];
        snprintf(path, sizeof path, "%s/%s", ref->path, entry->d_name);
        struct stat st;
        if (stat(path, &st) != 0) {
            ctx->gpr[3] = 0x8001002Bu; // entry disappeared or cannot be inspected
            break;
        }
        uint32_t out = entries + count * 312;
        memset(vm_base + out, 0, 312);
        bool directory = (st.st_mode & S_IFDIR) != 0;
        write_stat(out, (directory ? CELL_FS_S_IFDIR : CELL_FS_S_IFREG) |
                        (uint32_t(st.st_mode) & 0777), uint64_t(st.st_size));
        vm_write64(out + 0x0C, uint64_t(st.st_atime));
        vm_write64(out + 0x14, uint64_t(st.st_mtime));
        vm_write64(out + 0x1C, uint64_t(st.st_ctime));
        size_t length = strlen(entry->d_name);
        if (length > 255) length = 255;
        vm_base[out + 52] = directory ? CELL_FS_TYPE_DIR : CELL_FS_TYPE_REG;
        vm_base[out + 53] = uint8_t(length);
        memcpy(vm_base + out + 54, entry->d_name, length);
    }
    vm_write32(count_ptr, count);
}

static void cellFsClosedir(ppu_context* ctx)
{
    int fd = (int)(uint32_t)ctx->gpr[3];
    FsEntry* e = fd_unlink(fd, true);
    if (!e) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    fs_entry_put(e);   /* closedir now, or when the last in-flight readdir ends */
    ctx->gpr[3] = CELL_OK;
}

#ifdef _WIN32
#include <direct.h>
#define HOST_MKDIR(p) _mkdir(p)
#else
#define HOST_MKDIR(p) mkdir((p), 0777)
#endif

/* Create `path` and any missing parent dirs on the host. Returns 0 on
 * success or if the directory already exists. */
static int host_mkdir_p(const char* path)
{
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && (tmp[len-1] == '/' || tmp[len-1] == '\\')) tmp[--len] = 0;
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') { char c = *p; *p = 0; HOST_MKDIR(tmp); *p = c; }
    }
    int r = HOST_MKDIR(tmp);
    if (r != 0) { struct stat st; if (stat(tmp, &st) == 0 && (st.st_mode & S_IFDIR)) r = 0; }
    return r;
}

/* cellFsMkdir(path, mode): create the guest directory on the host. A no-op stub
 * here silently breaks games that create then poll a dir (e.g. LBP's boot waits
 * for /dev_hdd0/game/<title>/USRDIR to appear). Create parents too. */
static void cellFsMkdir(ppu_context* ctx)
{
    char gpath[1024], hpath[1100];
    guest_strcpy(gpath, (uint32_t)ctx->gpr[3], sizeof gpath);
    host_path(hpath, sizeof hpath, gpath, false);
    int r = host_mkdir_p(hpath);
    if (FS_DBG_ENV("PS3_FSLOG")) fprintf(stderr, "[fs] mkdir '%s' -> '%s' (%s)\n", gpath, hpath, r == 0 ? "OK" : "FAIL");
    ctx->gpr[3] = CELL_OK;   /* existing dir is benign for boot */
}
static void cellFsRmdir(ppu_context* ctx)  { ctx->gpr[3] = CELL_OK; }
static void cellFsUnlink(ppu_context* ctx) { ctx->gpr[3] = CELL_OK; }
static void cellFsFsync(ppu_context* ctx)
{
    int fd = (int)(uint32_t)ctx->gpr[3];
    FsRef ref(fd, false);
    if (!ref) { ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_EBADF; return; }
    fflush(ref->f);
    ctx->gpr[3] = CELL_OK;
}
/* File-area preallocation (LBP cache warm-up spams this): host filesystems
 * grow files on write, so accepting is correct -- no preallocation needed. */
static void cellFsAllocateFileAreaWithoutZeroFill(ppu_context* ctx) { ctx->gpr[3] = CELL_OK; }

/* Free space for (path, u32* block_size, u64* free_block_count). Unregistered,
 * the call took the unresolved-NID path: CELL_OK with both out-params left as
 * unwritten, so a title sizing a cache read whatever was there. Report a
 * 4 KiB block and 32 GiB free: enough for any cache, and the same on every host. */
static void cellFsGetFreeSize(ppu_context* ctx)
{
    uint32_t bs = (uint32_t)ctx->gpr[4], fb = (uint32_t)ctx->gpr[5];
    if (bs) vm_write32(bs, 4096);
    if (fb) vm_write64(fb, (32ULL << 30) / 4096);
    ctx->gpr[3] = CELL_OK;
}
static void cellFsChmod(ppu_context* ctx) { ctx->gpr[3] = CELL_OK; }   /* host ignores PS3 mode bits */
static void cellFsUtime(ppu_context* ctx) { ctx->gpr[3] = CELL_OK; }   /* timestamps are not modelled */
/* SDATA opened from an already-open fd is not implemented: fail visibly rather
 * than return CELL_OK with *sdata_fd never written. */
static void cellFsSdataOpenByFd(ppu_context* ctx)
{
    static int n;
    if (PS3_LOG_FIRST(n, 4)) fprintf(stderr, "[fs] cellFsSdataOpenByFd(fd=%d) not implemented -> CELL_ENOSYS\n",
                         (int)(uint32_t)ctx->gpr[3]);
    ctx->gpr[3] = (uint64_t)(int64_t)CELL_FS_ENOSYS;
}

/* ---- cellFs AIO -----------------------------------------------------------
 *
 * Scott Pilgrim loads everything through cellFsAioRead: it opens gamedata.fat
 * with cellFsOpen and then never calls cellFsRead again. With the AIO NIDs
 * unresolved, its loader thread submitted requests that nothing ever completed
 * and the whole boot parked -- one open, no reads, and the main thread spinning.
 *
 * CellFsAio, big-endian, 0x28 bytes:
 *   0x00 u32 fd    0x08 u64 offset    0x10 u32 buf    0x18 u64 size    0x20 u64 user_data
 *
 * The completion callback is (CellFsAio* aio, s32 error, s32 id, u64 size).
 *
 * ponytail: the read runs synchronously and the callback fires before the
 * submit call returns. A title that submits, THEN arms the thing the callback
 * signals, would miss it -- move completion to a worker thread if one shows up.
 */
#ifdef _WIN32
#  define HOST_FSEEK64(f,off) _fseeki64((f), (__int64)(off), SEEK_SET)
#  define HOST_FTELL64(f)     _ftelli64(f)
#  define HOST_LOCKFILE(f)    _lock_file(f)
#  define HOST_UNLOCKFILE(f)  _unlock_file(f)
#else
#  define HOST_FSEEK64(f,off) fseeko((f), (off_t)(off), SEEK_SET)
#  define HOST_FTELL64(f)     ftello(f)
#  define HOST_LOCKFILE(f)    flockfile(f)
#  define HOST_UNLOCKFILE(f)  funlockfile(f)
#endif

static uint32_t guest_be32(uint32_t a)
{
    if (ppu_vm_size && (uint64_t)a + 4 > ppu_vm_size) return 0;
    return ((uint32_t)vm_base[a] << 24) | ((uint32_t)vm_base[a+1] << 16) |
           ((uint32_t)vm_base[a+2] << 8) | (uint32_t)vm_base[a+3];
}
static uint64_t guest_be64(uint32_t a)
{
    return ((uint64_t)guest_be32(a) << 32) | guest_be32(a + 4);
}

static void cellFsAioInit(ppu_context* ctx)   { ctx->gpr[3] = CELL_OK; }
static void cellFsAioFinish(ppu_context* ctx) { ctx->gpr[3] = CELL_OK; }
/* Nothing is ever outstanding, so a cancel has nothing to find. Real cellFs
 * answers CELL_FS_ENOENT for an unknown id and callers treat that as "already
 * done", which is exactly true here. */
static void cellFsAioCancel(ppu_context* ctx) { ctx->gpr[3] = CELL_OK; }

static void cellFsAioRead(ppu_context* ctx)
{
    uint32_t aio    = (uint32_t)ctx->gpr[3];
    uint32_t id_ptr = (uint32_t)ctx->gpr[4];
    uint32_t cb_opd = (uint32_t)ctx->gpr[5];

    int      fd     = (int)guest_be32(aio + 0x00);
    uint64_t offset = guest_be64(aio + 0x08);
    uint32_t buf    = guest_be32(aio + 0x10);
    uint64_t size   = guest_be64(aio + 0x18);

    static std::atomic<int32_t> s_next_id{1};
    int32_t id = s_next_id++;
    if (id_ptr) vm_write32(id_ptr, (uint32_t)id);

    size_t n = 0;
    int32_t err = CELL_FS_EBADF;
    if (FsRef ref{fd, false}) {
        if (ppu_vm_size && (uint64_t)buf + size > ppu_vm_size) size = ppu_vm_size - buf;
        fs_prefault(buf, size);
        /* AIO reads are absolute: they must not move the fd's own position,
         * and the guest issues them from several threads at once (FIOS media
         * threads, audio streamers) on the same fd as its plain reads. A bare
         * seek + read on the shared FILE* did both: another thread's seek
         * could land between the two, and the next cellFsRead continued from
         * wherever the AIO stopped. Hold the stream lock across seek, read
         * and the seek back (stdio's own calls take the same lock). The
         * reference keeps a racing cellFsClose from closing the stream under it. */
        FILE* f = ref->f;
        HOST_LOCKFILE(f);
        const int64_t pos = (int64_t)HOST_FTELL64(f);
        if (HOST_FSEEK64(f, offset) == 0)
            n = fread(vm_base + buf, 1, (size_t)size, f);
        if (pos >= 0) HOST_FSEEK64(f, pos);
        HOST_UNLOCKFILE(f);
        err = CELL_OK;
    }
    if (FS_DBG_ENV("PS3_FSLOG"))
        fprintf(stderr, "[fs] aio read id=%d fd=%d off=%llu size=%llu -> %zu\n",
                id, fd, (unsigned long long)offset, (unsigned long long)size, n);

    ctx->gpr[3] = CELL_OK;
    if (cb_opd) ps3_invoke_guest(cb_opd, aio, (uint64_t)(int64_t)err,
                                 (uint64_t)(int64_t)id, (uint64_t)n, 0, 0, 0, 0);
}

extern "C" void ppu_fs_register(void)
{
    ps3_hle_register_ctx(ps3_compute_nid("cellFsOpen"),     "cellFsOpen",     cellFsOpen);
    /* Register by the literal import NID: LBP imports 0xB1840B53 for
     * cellFsSdataOpen, which ps3_compute_nid("cellFsSdataOpen") does NOT match
     * (the real exported symbol name differs from the friendly name). */
    ps3_hle_register_ctx(0xB1840B53u, "cellFsSdataOpen", cellFsSdataOpen);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsClose"),    "cellFsClose",    cellFsClose);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsRead"),     "cellFsRead",     cellFsRead);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsWrite"),    "cellFsWrite",    cellFsWrite);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsLseek"),    "cellFsLseek",    cellFsLseek);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsFGetBlockSize"), "cellFsFGetBlockSize", cellFsFGetBlockSize);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsGetBlockSize"),  "cellFsGetBlockSize",  cellFsGetBlockSize);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsStat"),     "cellFsStat",     cellFsStat);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsFstat"),    "cellFsFstat",    cellFsFstat);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsOpendir"),  "cellFsOpendir",  cellFsOpendir);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsGetDirectoryEntries"), "cellFsGetDirectoryEntries", cellFsGetDirectoryEntries);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsReaddir"),  "cellFsReaddir",  cellFsReaddir);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsClosedir"), "cellFsClosedir", cellFsClosedir);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsMkdir"),    "cellFsMkdir",    cellFsMkdir);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsRmdir"),    "cellFsRmdir",    cellFsRmdir);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsUnlink"),   "cellFsUnlink",   cellFsUnlink);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsFsync"),    "cellFsFsync",    cellFsFsync);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsGetFreeSize"),   "cellFsGetFreeSize",   cellFsGetFreeSize);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsChmod"),         "cellFsChmod",         cellFsChmod);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsUtime"),         "cellFsUtime",         cellFsUtime);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsSdataOpenByFd"), "cellFsSdataOpenByFd", cellFsSdataOpenByFd);
    ps3_hle_register_ctx(ps3_compute_nid("cellFsAllocateFileAreaWithoutZeroFill"),
                         "cellFsAllocateFileAreaWithoutZeroFill", cellFsAllocateFileAreaWithoutZeroFill);
    /* AIO by literal import NID -- ps3_compute_nid() of the friendly name does
     * not match the exported symbols. */
    ps3_hle_register_ctx(0xDB869F20u, "cellFsAioInit",   cellFsAioInit);
    ps3_hle_register_ctx(0x9F951810u, "cellFsAioFinish", cellFsAioFinish);
    ps3_hle_register_ctx(0xC1C507E7u, "cellFsAioRead",   cellFsAioRead);
    ps3_hle_register_ctx(0x7F13FC8Cu, "cellFsAioCancel", cellFsAioCancel);
}
