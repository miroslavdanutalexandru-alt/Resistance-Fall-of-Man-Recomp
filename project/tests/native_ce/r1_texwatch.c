/* C11: OLD tw_poll on CE's texture cache (r1_texwatch.h). */
#include "r1_texwatch.h"
#include "ps3emu/vm_watch.h"
#include <stdlib.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

extern uint8_t* vm_base;

/* OLD texwatch_mode: atoi, clamped to 0..2; CE's own off switch is honoured too. */
int r1_tw_parse(const char* writewatch, const char* ce_watch)
{
    if (ce_watch && *ce_watch == '0') return 0;
    int v = writewatch ? atoi(writewatch) : 1;
    if (v < 0) v = 0;
    if (v > 2) v = 2;
    return v;
}

int r1_tw_mode(void)
{
    static int v = -1;
    if (v < 0) v = r1_tw_parse(getenv("RSX_TEX_WRITEWATCH"), getenv("RSX_TEX_WATCH"));
    return v;
}

int r1_tw_available(void)
{
    const int m = r1_tw_mode();
    if (!m) return vm_watch_available();
#ifdef _WIN32
    if (m == 2 && !getenv("RSX_TEX_WATCH_CHECK")) _putenv_s("RSX_TEX_WATCH_CHECK", "1");
    return vm_base != NULL;
#else
    return 0;
#endif
}

#ifdef _WIN32
static uint32_t* s_tw_gen;   /* per 4 KB guest page, the whole 32-bit space (4 MB) */
static uint32_t s_tw_clock = 1;
static void** s_tw_pages;
static size_t s_tw_cap;
static SRWLOCK s_tw_lock = SRWLOCK_INIT;

/* Highest page generation of [off, off + nb) after taking in its pending writes; 0 = not watched. */
static uint32_t tw_poll_body(uint32_t off, uint32_t nb)
{
    if (!nb || !vm_base) return 0;
    if (!s_tw_gen && !(s_tw_gen = (uint32_t*)calloc((size_t)1 << 20, sizeof(uint32_t)))) return 0;
    const uint64_t first = (uint64_t)off >> 12, last = ((uint64_t)off + nb - 1u) >> 12;
    if (last >= ((uint64_t)1 << 20)) return 0;
    const size_t np = (size_t)(last - first + 1u);
    if (np > s_tw_cap) {
        void** p = (void**)realloc(s_tw_pages, np * sizeof(void*));
        if (!p) return 0;
        s_tw_pages = p; s_tw_cap = np;
    }
    ULONG_PTR n = (ULONG_PTR)np;
    ULONG gran = 0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, vm_base + (first << 12), (SIZE_T)(np << 12),
                      s_tw_pages, &n, &gran) != 0 || gran != 4096u)
        return 0;
    /* a reported page gets its new generation before anyone can look again */
    if (n) {
        const uint32_t g = ++s_tw_clock;
        for (ULONG_PTR k = 0; k < n; k++)
            s_tw_gen[((uintptr_t)s_tw_pages[k] - (uintptr_t)vm_base) >> 12] = g;
    }
    uint32_t mx = 1;
    for (uint64_t p = first; p <= last; p++) if (s_tw_gen[p] > mx) mx = s_tw_gen[p];
    return mx;
}
#endif

uint64_t r1_tw_arm(uint32_t ea, uint32_t len, uint32_t* unwatched)
{
    if (!r1_tw_mode()) return vm_watch_arm(ea, len, unwatched);
#ifdef _WIN32
    AcquireSRWLockExclusive(&s_tw_lock);
    const uint32_t g = tw_poll_body(ea, len);
    ReleaseSRWLockExclusive(&s_tw_lock);
    if (unwatched) *unwatched = g ? 0u : 1u;
    return g;
#else
    if (unwatched) *unwatched = 1;
    return 0;
#endif
}
