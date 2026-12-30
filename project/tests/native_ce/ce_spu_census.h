/* S5 (R1_SPEEDUP_CANDIDATES.md): SPU interpreter-takeover census, off by default. R1_SPU_INTERP_CENSUS=1 counts every
 * entry into CE's SPU interpreter for the whole run, keyed by the owning image and the canonical LS pc that CE's
 * SPU_INTERP_STATS already credits (a lift missing that entry point), with calls and interpreted steps. The table is
 * printed at exit sorted by steps. CE's periodic SPU_INTERP_STATS window is unchanged. Hooked into a generated copy of
 * runtime/spu/spu_interp.c by ce_spu.cmake. Counts are unlocked like CE's; only slot claims are atomic. A nested
 * interpreter run leaves the outer run's remaining steps on the inner entry. */
#ifndef R1_CE_SPU_CENSUS_H
#define R1_CE_SPU_CENSUS_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>
#ifndef SPU_THREAD_LOCAL
#define SPU_THREAD_LOCAL __declspec(thread)
#endif

void ps3_exit_hook_register(void (*fn)(void));

enum { R1_CENSUS_N = 1024, R1_CENSUS_TOP = 40 };
typedef struct { volatile long long key, calls, steps; } r1_census_ent;
static r1_census_ent s_r1_census[R1_CENSUS_N];
static volatile long long s_r1_census_lost;
static volatile long s_r1_census_on = -1;
static SPU_THREAD_LOCAL r1_census_ent* s_r1_census_cur;

static void r1_census_report(FILE* out)
{
    long long calls = 0, steps = 0;
    int used = 0;
    for (int i = 0; i < R1_CENSUS_N; i++)
        if (s_r1_census[i].key) { used++; calls += s_r1_census[i].calls; steps += s_r1_census[i].steps; }
    fprintf(out, "[spu-census] %d interpreter entries, %lld calls, %lld steps", used, calls, steps);
    if (s_r1_census_lost) fprintf(out, ", %lld calls past the %d-entry table", s_r1_census_lost, R1_CENSUS_N);
    fprintf(out, "\n");
    unsigned char shown[R1_CENSUS_N];
    memset(shown, 0, sizeof shown);
    for (int r = 0; r < R1_CENSUS_TOP; r++) {
        int best = -1;
        for (int i = 0; i < R1_CENSUS_N; i++)
            if (s_r1_census[i].key && !shown[i] && (best < 0 || s_r1_census[i].steps > s_r1_census[best].steps)) best = i;
        if (best < 0) break;
        shown[best] = 1;
        const r1_census_ent* e = &s_r1_census[best];
        const uint64_t k = (uint64_t)e->key;
        fprintf(out, "[spu-census]   img=%d ls=0x%05X calls=%lld steps=%lld (%.1f%%)\n", (int)(uint32_t)(k >> 32),
                (unsigned)(k & 0x3FFFCu), e->calls, e->steps, steps ? 100.0 * (double)e->steps / (double)steps : 0.0);
    }
    fflush(out);
}

static void r1_census_exit(void) { r1_census_report(stderr); }

static int r1_census_on(void)
{
    long on = s_r1_census_on;
    if (on >= 0) return (int)on;
    const char* e = getenv("R1_SPU_INTERP_CENSUS");
    on = (e && *e && strcmp(e, "0") != 0) ? 1 : 0;
    if (_InterlockedCompareExchange(&s_r1_census_on, on, -1) == -1 && on) ps3_exit_hook_register(r1_census_exit);
    return (int)s_r1_census_on;
}

/* An interpreter entry at the canonical pc of image img (CE's owner/key); later steps on this thread count to it. */
static void r1_census_enter(int img, uint32_t pc)
{
    const long long key = (long long)(((uint64_t)(uint32_t)img << 32) | (pc & 0x3FFFCu) | 1u);
    uint32_t h = (uint32_t)(((uint64_t)key * 0x9E3779B97F4A7C15ull) >> 54);
    for (int n = 0; n < R1_CENSUS_N; n++, h = (h + 1) & (R1_CENSUS_N - 1)) {
        r1_census_ent* e = &s_r1_census[h];
        long long k = e->key;
        if (!k) k = _InterlockedCompareExchange64(&e->key, key, 0);
        if (!k || k == key) {
            e->calls++;
            s_r1_census_cur = e;
            return;
        }
    }
    _InterlockedIncrement64(&s_r1_census_lost);
    s_r1_census_cur = NULL;
}

static inline void r1_census_step(void)
{
    r1_census_ent* e = s_r1_census_cur;
    if (e) e->steps++;
}
#endif
