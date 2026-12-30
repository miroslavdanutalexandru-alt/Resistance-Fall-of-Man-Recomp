/* Native kernel differential for R1 jobmod 96bc RenderMatsUpdate func_4650
 * (tools/r1_native_jobs.py flow kind, bit 11): the lifted loop vs the gated
 * register-hoisted kernel from the same seeded registers and local store.
 * Registers, the whole LS, pc, steps, the pending transfer and the exit stub
 * hits must match byte for byte: native mask on (host MXCSR and the game's
 * 0xFFC0 FTZ/DAZ/RZ), steps 0, stack-reset hint, pending interrupt, mask 0.
 * Then lifted vs native time per iteration (Release flags). Built by
 * selfloop_fixture/CMakeLists.txt (cases.inc from extract.py, flow pick). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xmmintrin.h>
#include "spu_context.h"
#include "spu_helpers.h"

static unsigned g_stub_hits;
typedef struct { const char* name; uint32_t entry; void (*orig)(spu_context*);
                 void (*loop)(spu_context*); int fwds; } sl_case;

#include "ce_spu_selfloop.h"
#include "r1_native_jobs.h"
volatile long long g_r1_native_jobs = -1;
long long r1_native_jobs_init(void) { return g_r1_native_jobs = 0; }
volatile int g_spu_selfloop_ce = 1;
int spu_selfloop_ce_init(void) { return 1; }
volatile int g_spu_direct = 1;
int g_spu_hop_slow;
volatile int g_yz_lockstep_on;
unsigned g_spu_stack_reset_count;
uint8_t g_spu_stack_reset_hint[1024];
void* volatile g_pm_flow_ctx;
uint32_t g_pm_flow_buf[8192];
volatile unsigned g_pm_flow_n;
void spu_indirect_branch(spu_context* ctx) { (void)ctx; }
int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t lsa, int is_write, const uint8_t* p, uint32_t pc, uint32_t lr)
{ (void)lsa; (void)is_write; (void)p; (void)pc; (void)lr; abort(); }
void (*spu_lifted_lookup(const spu_context* ctx, uint32_t lsa))(spu_context*)
{ (void)ctx; (void)lsa; return NULL; }

#include "cases.inc"

#define NSEEDS 400
#define LS_SIZE (256u * 1024u)
static uint8_t ls_a[LS_SIZE], ls_b[LS_SIZE], ls0[LS_SIZE];
static spu_context ca, cb, c0;
static uint64_t s_rng;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return (uint32_t)(s_rng >> 16);
}
static void put32(uint32_t a, uint32_t v)
{
    ls0[a] = (uint8_t)(v >> 24); ls0[a + 1] = (uint8_t)(v >> 16);
    ls0[a + 2] = (uint8_t)(v >> 8); ls0[a + 3] = (uint8_t)v;
}
static void splat(int r, uint32_t v) { for (int l = 0; l < 4; l++) c0.gpr[r]._u32[l] = v; }
static void quad(int r, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{ c0.gpr[r]._u32[0] = a; c0.gpr[r]._u32[1] = b; c0.gpr[r]._u32[2] = c; c0.gpr[r]._u32[3] = d; }

/* Loop: r36 += 1 until it equals r83 (lane 0). Streams r85 (+16), r82 (+64),
 * r80 (+64), r33 (fixed 48 B), output r29 (+48). Shuffle controls r23 / r27 /
 * r34 / r35 / r37 and scales r30..r32 are loop invariants. Even seeds floats in
 * [-4, 4), odd seeds raw bytes (NaN / denormal / inf); every 3rd seed the job's
 * own control shapes (word splat, word insert), else random controls; every
 * 5th seed the output overlaps an input stream. mode 2 = bench (n given). */
static unsigned seed(unsigned s, int mode, unsigned n)
{
    s_rng = 0x9E3779B97F4A7C15ull ^ (s * 0x100000001B3ull) ^ 0x4650u;
    memset(&c0, 0, sizeof c0);
    for (unsigned i = 0; i < LS_SIZE; i += 4) {
        if ((s & 1) && mode != 2) { put32(i, rnd() ^ rnd() << 16); continue; }
        float f = (float)((int32_t)(rnd() % 2048u) - 1024) / 256.0f;
        uint32_t w; memcpy(&w, &f, 4);
        put32(i, w);
    }
    for (int r = 0; r < 128; r++)
        for (int l = 0; l < 4; l++) c0.gpr[r]._u32[l] = rnd();
    const unsigned iters = mode == 2 ? n : s % 8 == 0 ? 1 : 1 + rnd() % 600u;
    const uint32_t i0 = rnd() % 1000u;
    c0.gpr[36]._u32[0] = i0;
    c0.gpr[83]._u32[0] = i0 + iters;
    c0.gpr[85]._u32[0] = 0x04000u + (rnd() % 0x100u & ~15u);
    c0.gpr[82]._u32[0] = 0x08000u + (rnd() % 0x100u & ~15u);
    c0.gpr[80]._u32[0] = 0x14000u + (rnd() % 0x100u & ~15u);
    c0.gpr[33]._u32[0] = 0x3E000u + (rnd() % 0x100u & ~15u);
    c0.gpr[29]._u32[0] = 0x28000u + (rnd() % 0x100u & ~15u);
    if (mode != 2 && s % 5 == 0) {
        const uint32_t over[3] = { c0.gpr[82]._u32[0], c0.gpr[80]._u32[0], c0.gpr[85]._u32[0] + 16u };
        c0.gpr[29]._u32[0] = over[rnd() % 3u];
    }
    if (mode == 2 || s % 3 == 0) {
        splat(23, 0x00010203u);                                        /* word 0 splat */
        quad(27, 0x00010203u, 0x04050607u, 0x08090A0Bu, 0x1C1D1E1Fu);  /* xyz | b.w */
        quad(37, 0x10111213u, 0x14151617u, 0x18191A1Bu, 0x1C1D1E1Fu);
        quad(35, 0x00010203u, 0x10111213u, 0x18191A1Bu, 0x1C1D1E1Fu);
        quad(34, 0x10111213u, 0x14151617u, 0x00010203u, 0x1C1D1E1Fu);
        for (int r = 30; r <= 32; r++) {
            float f = (float)((int32_t)(rnd() % 512u) - 256) / 128.0f;
            uint32_t w; memcpy(&w, &f, 4); splat(r, w);
        }
    }
    c0.gpr[0]._u32[0] = 0x2000u;
    c0.gpr[1]._u32[0] = 0x3F000u + (rnd() % 0x800u & ~15u);
    c0.pc = 0x4650u;
    c0.image_id = 10;
    c0.steps = 1;
    c0.policy_mode = 1;
    return iters;
}

static int pair(const sl_case* t, unsigned s, const char* what)
{
    unsigned h0 = g_stub_hits;
    ca = c0; memcpy(ls_a, ls0, LS_SIZE); ca.ls = ls_a; SPU_TRAMPOLINE_FN(&ca) = 0; t->orig(&ca);
    unsigned ha = g_stub_hits - h0; h0 = g_stub_hits;
    cb = c0; memcpy(ls_b, ls0, LS_SIZE); cb.ls = ls_b; SPU_TRAMPOLINE_FN(&cb) = 0; t->loop(&cb);
    unsigned hb = g_stub_hits - h0;
    int bad = 0;
    if (memcmp(ca.gpr, cb.gpr, sizeof ca.gpr)) bad |= 1;
    if (memcmp(ls_a, ls_b, LS_SIZE)) bad |= 2;
    if (ca.pc != cb.pc) bad |= 4;
    if (SPU_TRAMPOLINE_FN(&ca) != SPU_TRAMPOLINE_FN(&cb)) bad |= 8;
    if (ca.steps != cb.steps) bad |= 16;
    if (ha != hb) bad |= 32;
    if (bad) fprintf(stderr, "FAIL %s %s seed %u: mismatch mask %d\n", what, t->name, s, bad);
    return !bad;
}

static double bench(void (*fn)(spu_context*), spu_context* c, uint8_t* ls, int reps)
{
    struct timespec a, b;
    timespec_get(&a, TIME_UTC);
    for (int i = 0; i < reps; i++) {
        *c = c0; c->ls = ls; SPU_TRAMPOLINE_FN(c) = 0; fn(c);
    }
    timespec_get(&b, TIME_UTC);
    return ((double)(b.tv_sec - a.tv_sec) * 1e9 + (double)(b.tv_nsec - a.tv_nsec)) / 1e3 / reps;
}

int main(void)
{
    int fails = 0;
    const sl_case* t = &k_cases[0];
    const unsigned csr0 = _mm_getcsr();
    unsigned looped = 0, changed = 0;
    unsigned long long iters = 0;
    for (int fp = 0; fp < 2; fp++) {
        _mm_setcsr(fp ? 0xFFC0u : csr0);
        g_r1_native_jobs = 0xFFF;
        for (unsigned s = 0; s < NSEEDS; s++) {
            const unsigned n = seed(s, 0, 0);
            looped += n > 1; iters += n;
            fails += !pair(t, s, fp ? "native/FFC0" : "native");
            changed += memcmp(ls_a, ls0, LS_SIZE) != 0;
        }
    }
    for (unsigned s = 0; s < 40; s++) { seed(s, 0, 0); c0.steps = 0; fails += !pair(t, s, "steps0"); }
    for (unsigned s = 0; s < 40; s++) {
        seed(s, 0, 0);
        memset(g_spu_stack_reset_hint, 1, sizeof g_spu_stack_reset_hint);
        fails += !pair(t, s, "hint");
        memset(g_spu_stack_reset_hint, 0, sizeof g_spu_stack_reset_hint);
    }
    for (unsigned s = 0; s < 40; s++) {
        seed(s, 0, 0); c0.int_enable = 1; c0.event_status = 1; c0.event_mask = 1;
        fails += !pair(t, s, "irq");
    }
    g_r1_native_jobs = 0x7FF;   /* bit 11 clear: the lifted body runs */
    for (unsigned s = 0; s < 40; s++) { seed(s, 0, 0); fails += !pair(t, s, "mask0"); }
    g_r1_native_jobs = 0xFFF;
    printf("%s: %u/%u seeds loop, %u wrote LS, %llu iterations, all compared\n",
           t->name, looped, 2 * NSEEDS, changed, iters);
    if (looped < NSEEDS || changed < NSEEDS) { fprintf(stderr, "FAIL: vacuous inputs\n"); fails++; }

    /* SPU_FLOAT_RZ cross-mode: lifted on the exact forms (host MXCSR, flag 0)
     * vs native on the RZ forms (MXCSR | 0xE040, flag 1), every seed */
    for (unsigned s = 0; s < NSEEDS; s++) {
        seed(s, 0, 0);
        unsigned h0 = g_stub_hits;
        _mm_setcsr(csr0); g_spu_float_rz = 0;
        ca = c0; memcpy(ls_a, ls0, LS_SIZE); ca.ls = ls_a; SPU_TRAMPOLINE_FN(&ca) = 0; t->orig(&ca);
        _mm_setcsr(csr0 | 0xE040u); g_spu_float_rz = 1;
        cb = c0; memcpy(ls_b, ls0, LS_SIZE); cb.ls = ls_b; SPU_TRAMPOLINE_FN(&cb) = 0; t->loop(&cb);
        _mm_setcsr(csr0); g_spu_float_rz = 0;
        if (memcmp(ca.gpr, cb.gpr, sizeof ca.gpr) || memcmp(ls_a, ls_b, LS_SIZE) || ca.pc != cb.pc ||
            g_stub_hits - h0 != 2) { fprintf(stderr, "FAIL rz-cross seed %u\n", s); fails++; }
    }

    /* timing, job-shaped inputs; interleaved lifted/native; exact forms
     * (R1 today) then SPU_FLOAT_RZ forms */
    static const unsigned ns[] = { 64, 256, 1024 };
    for (int rz = 0; rz < 2; rz++) {
    _mm_setcsr(rz ? csr0 | 0xE040u : 0xFFC0u);
    g_spu_float_rz = rz;
    printf(" %s\n", rz ? "SPU_FLOAT_RZ=1" : "exact forms");
    for (unsigned k = 0; k < 3; k++) {
        double to = 0, tn = 0;
        int wins = 0;
        for (unsigned p = 0; p < 6; p++) {
            seed(1000 + p, 2, ns[k]);
            fails += !pair(t, 1000 + p, "bench");
            const double a = bench(t->orig, &ca, ls_a, 300), b = bench(t->loop, &cb, ls_b, 300);
            to += a; tn += b; wins += b < a;
        }
        printf("  n=%4u: lifted %8.2f us (%.2f ns/it)  native %8.2f us (%.2f ns/it)  x%.2f  native won %d/6\n",
               ns[k], to / 6, to / 6 * 1e3 / ns[k], tn / 6, tn / 6 * 1e3 / ns[k], to / tn, wins);
    }
    }
    g_spu_float_rz = 0;
    _mm_setcsr(csr0);
    if (fails) printf("rmats 4650: %d FAILED\n", fails);
    else printf("rmats 4650: all identical\n");
    return fails != 0;
}
