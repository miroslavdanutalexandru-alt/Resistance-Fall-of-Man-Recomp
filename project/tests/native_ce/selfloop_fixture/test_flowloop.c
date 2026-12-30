/* Native kernel differential for flow job loops (tools/r1_native_jobs.py flow
 * kind; jobmod 6dc2 igGeomCullClip 0x42C8 triangle cull, 0x4410 vertex
 * transform / clip codes): the lifted function with its real forwarder vs the
 * gated native kernel, from the same seeded registers and local store.
 * Registers, the whole local store, pc, steps and the pending transfer must
 * match byte for byte: with the in-place loop on (direct hops), with every
 * hop through the drain (steps 0, stack-reset hint, pending interrupt), with
 * the mask bit clear, and under the game's SPU MXCSR (0xFFC0: FTZ/DAZ, RZ).
 * Also prints lifted vs native time per case (meaningful only in a Release
 * configure: the Debug flags keep every helper out of line). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xmmintrin.h>
#include "spu_context.h"
#include "spu_helpers.h"

static unsigned g_stub_hits;
unsigned long long g_r1gc_42C8_iters, g_r1gc_42C8_stops;   /* r1gc_42C8.h bulk */
unsigned long long g_r1gc_4410_iters;                      /* r1gc_4410.h bulk */
int g_r1gc_off;
static int g_real;   /* 42C8: every seed with the job's invariants */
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

#define NSEEDS 300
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

/* LS: even seeds floats in [-4, 4) (small ints as halfwords too), odd seeds raw
 * random bytes (NaN / denormal / inf patterns). Loop bounds come from the
 * job's own inputs, seeded so each case iterates 0..~600 times. */
static unsigned seed(const sl_case* t, unsigned s)
{
    s_rng = 0x9E3779B97F4A7C15ull ^ (s * 0x100000001B3ull) ^ t->entry;
    memset(&c0, 0, sizeof c0);
    for (unsigned i = 0; i < LS_SIZE; i += 4) {
        if (s & 1) { put32(i, rnd() ^ rnd() << 16); continue; }
        float f = (float)((int32_t)(rnd() % 2048u) - 1024) / 256.0f;
        uint32_t w; memcpy(&w, &f, 4);
        put32(i, w);
    }
    for (int r = 0; r < 128; r++)
        for (int l = 0; l < 4; l++) c0.gpr[r]._u32[l] = rnd();
    c0.gpr[0]._u32[0] = 0x2000u;
    c0.gpr[1]._u32[0] = 0x3F000u + (rnd() % 0x800u & ~15u);
    unsigned iters = 0;
    if (t->entry == 0x42C8u) {
        /* r11 walks the index list by 6 while r11 + 6 <= r28 */
        uint32_t r11 = 0x1000u + rnd() % 0x8000u;
        iters = s % 8 == 0 ? 0 : rnd() % 200u;
        c0.gpr[11]._u32[0] = r11;
        c0.gpr[28]._u32[0] = s % 8 == 0 ? r11 + rnd() % 6u : r11 + 6u * iters;
        if (s % 3 != 0 || g_real) {
            if (g_real == 2) { iters = 199; c0.gpr[28]._u32[0] = r11 + 6u * iters; }
            /* the job's invariants (LS 0x74C0..0x7590 constants; r1gc_42C8.h
             * bulk engages): indices = base + 0..1023 into 16-byte vertices at
             * r29 whose word 3 is mostly the clip-code pattern; output r9
             * apart, in place behind r11, ahead of r11, or over the vertices */
            static const uint32_t k26[4] = { 0x04050607u, 0x08090A0Bu, 0x00010203u, 0x00010203u };
            const uint32_t sign[3] = { 0x3F800000u, 0xBF800000u, 0 };
            const uint32_t base = rnd() % 0x8000u, r17 = 0xA000u + (rnd() % 0x100u & ~15u);
            const uint32_t r29 = 0x20000u, r27 = rnd() % 4u ? 0xFFFFu : 0xFFFFFFFFu;
            const uint32_t s31 = sign[rnd() % 3u], s30 = rnd() % 4u ? 0 : 0xFFFFFFFFu;
            for (int l = 0; l < 4; l++) {
                c0.gpr[21]._u32[l] = 4; c0.gpr[22]._u32[l] = 2; c0.gpr[32]._u32[l] = 30;
                c0.gpr[26]._u32[l] = k26[l]; c0.gpr[34]._u32[l] = 0x08090A0Bu;
                c0.gpr[27]._u32[l] = r27; c0.gpr[33]._u32[l] = 0xFFFF0011u;
                c0.gpr[35]._u32[l] = 0; c0.gpr[31]._u32[l] = s31; c0.gpr[30]._u32[l] = s30;
                c0.gpr[29]._u32[l] = r29; c0.gpr[17]._u32[l] = r17;
            }
            ls0[r17 + 30] = (uint8_t)(base >> 8); ls0[r17 + 31] = (uint8_t)base;
            for (uint32_t a = r11 - 64u; a < r11 + 6u * iters + 64u; a += 2) {
                const uint32_t v = base + rnd() % 1024u;
                ls0[a] = (uint8_t)(v >> 8); ls0[a + 1] = (uint8_t)v;
            }
            for (uint32_t v = 0; v < 1024u; v++)
                if (rnd() % 8u) put32(r29 + v * 16u + 12u, 0xFFFF0011u);
            uint32_t r9;
            switch (rnd() % 8u) {
            case 0: r9 = r11; break;                                 /* overlaps the reads */
            case 1: r9 = r11 + 6u * (rnd() % 64u); break;            /* ahead */
            case 2: r9 = r29 + rnd() % 0x4000u; break;               /* over the vertices */
            case 3: case 4: r9 = r11 - 6u - 6u * (rnd() % 4u); break; /* in place */
            default: r9 = 0x30000u + rnd() % 0x4000u; break;         /* apart */
            }
            c0.gpr[9]._u32[0] = r9;
            if (g_real == 2) c0.gpr[9]._u32[0] = 0x30000u;   /* steady-state bench: output apart */
        }
    } else if (t->entry == 0x4410u) {
        /* 0x7B3C -> A; count at A+8 (0 = the early SPU_RET); stride byte A+13
         * (non-zero: the job would spin forever on 0); outputs from 0x75B0 /
         * 0x75C0 kept away from A */
        uint32_t A = 0x20000u + (rnd() % 0x4000u & ~15u);
        uint32_t count = s % 8 == 0 ? 0 : rnd() % 600u;
        put32(0x7B3Cu, A);
        put32(A + 8, count);
        ls0[A + 13] = (uint8_t)(1 + rnd() % 16u);
        put32(0x75A0u, 0x100u + rnd() % 0x1000u);
        put32(0x75B0u, 0x30000u + (rnd() % 0x1000u & ~15u));
        put32(0x75C0u, 0x38000u + (rnd() % 0x1000u & ~15u));
        iters = count / ls0[A + 13];
        if (g_real == 2) {   /* steady-state bench: 400 six-byte vertices */
            put32(A + 8, 2400u);
            ls0[A + 13] = 6;
            iters = 400;
        }
    }
    c0.pc = t->entry;
    c0.image_id = 3;
    c0.steps = 1;
    c0.policy_mode = 1;
    return iters;
}

static void (*canon(void (*fn)(spu_context*)))(spu_context*)
{
    for (unsigned i = 0; i < sizeof k_cases / sizeof k_cases[0]; i++)
        if (fn == k_cases[i].loop) return k_cases[i].orig;
    for (unsigned i = 0; i < sizeof k_fwd_map / sizeof k_fwd_map[0]; i++)
        if (fn == k_fwd_map[i][1]) return k_fwd_map[i][0];
    return fn;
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
    if (canon(SPU_TRAMPOLINE_FN(&ca)) != canon(SPU_TRAMPOLINE_FN(&cb))) bad |= 8;
    if (ca.steps != cb.steps) bad |= 16;
    if (ha != hb) bad |= 32;
    if (bad) fprintf(stderr, "FAIL %s %s seed %u: mismatch mask %d\n", what, t->name, s, bad);
    return !bad;
}

static void nop_fn(spu_context* c) { (void)c; }
static double bench(void (*fn)(spu_context*), spu_context* c, uint8_t* ls)
{
    struct timespec a, b;
    timespec_get(&a, TIME_UTC);
    for (int i = 0; i < 200; i++) {
        *c = c0; c->ls = ls; SPU_TRAMPOLINE_FN(c) = 0; fn(c);
    }
    timespec_get(&b, TIME_UTC);
    return ((double)(b.tv_sec - a.tv_sec) * 1e9 + (double)(b.tv_nsec - a.tv_nsec)) / 1e3 / 200.0;
}

int main(void)
{
    int fails = 0;
    const unsigned ncase = sizeof k_cases / sizeof k_cases[0];
    const unsigned csr0 = _mm_getcsr();
    for (unsigned k = 0; k < ncase; k++) {
        const sl_case* t = &k_cases[k];
        unsigned looped = 0, changed = 0;
        for (int fp = 0; fp < 2; fp++) {
            _mm_setcsr(fp ? 0xFFC0u : csr0);
            g_r1_native_jobs = 0x7FF;
            for (unsigned s = 0; s < NSEEDS; s++) {
                looped += seed(t, s) > 1;
                fails += !pair(t, s, fp ? "native/FFC0" : "native");
                changed += memcmp(ls_a, ls0, LS_SIZE) != 0;
            }
        }
        _mm_setcsr(csr0);
        /* every hop through the drain: first step, stack-reset hint, pending
         * interrupt; then the mask bit clear */
        for (unsigned s = 0; s < 40; s++) { seed(t, s); c0.steps = 0; fails += !pair(t, s, "steps0"); }
        for (unsigned s = 0; s < 40; s++) {
            seed(t, s);
            memset(g_spu_stack_reset_hint, 1, sizeof g_spu_stack_reset_hint);
            fails += !pair(t, s, "hint");
            memset(g_spu_stack_reset_hint, 0, sizeof g_spu_stack_reset_hint);
        }
        for (unsigned s = 0; s < 40; s++) {
            seed(t, s); c0.int_enable = 1; c0.event_status = 1; c0.event_mask = 1;
            fails += !pair(t, s, "irq");
        }
        g_r1_native_jobs = 0;
        for (unsigned s = 0; s < 40; s++) { seed(t, s); fails += !pair(t, s, "mask0"); }
        g_r1_native_jobs = 0x7FF;
        const unsigned long long bi = g_r1gc_42C8_iters, bs = g_r1gc_42C8_stops, b4 = g_r1gc_4410_iters;
        double to = 0, tn = 0, tg = 0;
        g_real = 1;
        for (unsigned s = 1; s < 64; s += 2) {
            seed(t, s * 4 + 2);
            to += bench(t->orig, &ca, ls_a);
            tn += bench(t->loop, &cb, ls_b);
            g_r1gc_off = 1;
            tg += bench(t->loop, &cb, ls_b);
            g_r1gc_off = 0;
        }
        g_real = 0;
        if (t->entry == 0x42C8u || t->entry == 0x4410u) {
            double so = 0, sn = 0, sg = 0;
            g_real = 2;
            for (unsigned s = 0; s < 16; s++) {
                seed(t, s * 2);
                fails += !pair(t, s * 2, "long");
                so += bench(t->orig, &ca, ls_a);
                sn += bench(t->loop, &cb, ls_b);
                g_r1gc_off = 1;
                sg += bench(t->loop, &cb, ls_b);
                g_r1gc_off = 0;
            }
            g_real = 0;
            printf("  %s, steady state: lifted %.2f us generated %.2f us bulk %.2f us\n",
                   t->entry == 0x42C8u ? "199 triangles, output apart" : "400 vertices",
                   so / 16, sg / 16, sn / 16);
        }
        if (k == 0) printf("ctx %zu B, empty run %.2f us\n", sizeof c0, bench(nop_fn, &ca, ls_a));
        printf("%-44s %u/%u seeds loop, %u wrote LS, identical; lifted %.2f us native %.2f us (x%.2f)"
               " generated only %.2f us\n",
               t->name, looped, 2 * NSEEDS, changed, to / 32, tn / 32, to / tn, tg / 32);
        if (looped < NSEEDS || changed < NSEEDS) { fprintf(stderr, "FAIL %s: vacuous inputs\n", t->name); fails++; }
        if (t->entry == 0x42C8u) {
            printf("  r1gc_42C8 bulk: %llu iterations, %llu early stops (checks)\n", bi, bs);
            if (bi < 10000 || bs < 20) { fprintf(stderr, "FAIL %s: bulk not exercised\n", t->name); fails++; }
        }
        if (t->entry == 0x4410u) {
            printf("  r1gc_4410 bulk: %llu iterations\n", b4);
            if (b4 < 2000) { fprintf(stderr, "FAIL %s: bulk not exercised\n", t->name); fails++; }
        }
    }
    if (fails) printf("flowloop: %d FAILED\n", fails);
    else printf("flowloop: all identical\n");
    return fails != 0;
}
