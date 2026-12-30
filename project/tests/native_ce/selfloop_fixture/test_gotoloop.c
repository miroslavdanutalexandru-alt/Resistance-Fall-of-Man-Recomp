/* Native kernel differential for direct-goto job loops (tools/r1_native_jobs.py
 * goto kind, eC400 0xCC78): the lifted function vs the gated native kernel,
 * from the same random registers and local store. Registers, the local store,
 * pc and the pending transfer must match byte for byte, and the gate must
 * decline (lifted body) when the mask bit is clear or SPU interrupts are on. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"

static unsigned g_stub_hits;
typedef struct { const char* name; uint32_t entry; void (*orig)(spu_context*);
                 void (*loop)(spu_context*); int sites; } sl_case;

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

/* LS: floats in [-4, 4). r1 (stack), r3 (state), r4 (input), r5 (output):
 * aligned LS addresses; r6: the sample count (0 = the no-loop path). */
static void seed(const sl_case* t, unsigned s)
{
    s_rng = 0x9E3779B97F4A7C15ull ^ (s * 0x100000001B3ull) ^ t->entry;
    memset(&c0, 0, sizeof c0);
    for (unsigned i = 0; i < LS_SIZE; i += 4) {
        float f = (float)((int32_t)(rnd() % 2048u) - 1024) / 256.0f;
        uint32_t w; memcpy(&w, &f, 4);
        ls0[i] = (uint8_t)(w >> 24); ls0[i + 1] = (uint8_t)(w >> 16);
        ls0[i + 2] = (uint8_t)(w >> 8); ls0[i + 3] = (uint8_t)w;
    }
    for (int r = 0; r < 128; r++)
        for (int l = 0; l < 4; l++) c0.gpr[r]._u32[l] = rnd();
    c0.gpr[1]._u32[0] = 0x3F000u + (rnd() % 0x800u & ~15u);
    c0.gpr[3]._u32[0] = 0x1000u + (rnd() % 0x8000u & ~15u);
    c0.gpr[4]._u32[0] = 0x10000u + (rnd() % 0x8000u & ~15u);
    c0.gpr[5]._u32[0] = 0x20000u + (rnd() % 0x8000u & ~15u);
    c0.gpr[6]._u32[0] = s % 8 == 0 ? 0 : s % 8 == 1 ? 1 : 1 + rnd() % 256u;
    c0.gpr[0]._u32[0] = 0x2000u;
    c0.pc = t->entry;
    c0.image_id = 3;
}

static int pair(const sl_case* t, unsigned s, const char* what)
{
    ca = c0; memcpy(ls_a, ls0, LS_SIZE); ca.ls = ls_a; SPU_TRAMPOLINE_FN(&ca) = 0; t->orig(&ca);
    cb = c0; memcpy(ls_b, ls0, LS_SIZE); cb.ls = ls_b; SPU_TRAMPOLINE_FN(&cb) = 0; t->loop(&cb);
    int bad = 0;
    if (memcmp(ca.gpr, cb.gpr, sizeof ca.gpr)) bad |= 1;
    if (memcmp(ls_a, ls_b, LS_SIZE)) bad |= 2;
    if (ca.pc != cb.pc) bad |= 4;
    if (SPU_TRAMPOLINE_FN(&ca) != SPU_TRAMPOLINE_FN(&cb)) bad |= 8;
    if (bad) fprintf(stderr, "FAIL %s %s seed %u: mismatch mask %d\n", what, t->name, s, bad);
    return !bad;
}

int main(void)
{
    int fails = 0;
    const unsigned ncase = sizeof k_cases / sizeof k_cases[0];
    for (unsigned k = 0; k < ncase; k++) {
        const sl_case* t = &k_cases[k];
        unsigned looped = 0, changed = 0;
        g_r1_native_jobs = 0x1FF;
        for (unsigned s = 0; s < NSEEDS; s++) {
            seed(t, s);
            fails += !pair(t, s, "native");
            looped += c0.gpr[6]._u32[0] > 1;
            changed += memcmp(ls_a, ls0, LS_SIZE) != 0;
        }
        /* declines: mask clear; interrupts enabled (the lifted label checks fire) */
        g_r1_native_jobs = 0;
        for (unsigned s = 0; s < 40; s++) { seed(t, s); fails += !pair(t, s, "mask0"); }
        g_r1_native_jobs = 0x1FF;
        for (unsigned s = 0; s < 40; s++) {
            seed(t, s); c0.int_enable = 1; c0.event_status = 1; c0.event_mask = 1;
            fails += !pair(t, s, "irq");
            if (SPU_TRAMPOLINE_FN(&cb) == 0) { fprintf(stderr, "FAIL irq %s: kernel ran\n", t->name); fails++; break; }
        }
        printf("%-44s %u/%u seeds loop, %u wrote LS, identical\n", t->name, looped, NSEEDS, changed);
        if (!looped || changed < NSEEDS / 2) { fprintf(stderr, "FAIL %s: vacuous inputs\n", t->name); fails++; }
    }
    if (fails) printf("gotoloop: %d FAILED\n", fails);
    else printf("gotoloop: all identical\n");
    return fails != 0;
}
