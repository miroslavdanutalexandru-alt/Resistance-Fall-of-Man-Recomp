/* Self-loop pass differential test (tools/spu_selfloop_ce.py, ce_spu_selfloop.h).
 *
 * Runs hot York loop functions from the plain relift as lifted and after the
 * pass, each under a drain loop that does what spu_drain_call + spu_hop +
 * spu_indirect_branch do for a plain self branch, from the same random
 * register file and local store. Every register, the local store, pc, steps,
 * the hop ring and the pending transfer must match byte for byte. Then each
 * reason the guard must refuse is checked to leave the lifted path alone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"

static unsigned g_stub_hits;
typedef struct { const char* name; uint32_t entry; void (*orig)(spu_context*);
                 void (*loop)(spu_context*); int sites; } sl_case;

#include "ce_spu_selfloop.h"
#ifdef R1NJ_TEST
/* Native kernel mode (tools/r1_native_jobs.py): "loop" is the self-loop pass
 * plus the gated native kernel; the mask selects native or the lifted body. */
#include <time.h>
#include "r1_native_jobs.h"
volatile long long g_r1_native_jobs = -1;
long long r1_native_jobs_init(void) { return g_r1_native_jobs = 0; }
#define NSEEDS 400
#else
#define NSEEDS 200
#endif

volatile int g_spu_selfloop_ce = -1;
int spu_selfloop_ce_init(void)
{
    const char* e = getenv("SPU_SELFLOOP");
    const int on = !(e && e[0] == '0' && !e[1]);
    g_spu_selfloop_ce = on;
    return on;
}
volatile int g_spu_direct = 1;
int g_spu_hop_slow;
volatile int g_yz_lockstep_on;
unsigned g_spu_stack_reset_count;
uint8_t g_spu_stack_reset_hint[1024];
void* volatile g_pm_flow_ctx;
uint32_t g_pm_flow_buf[8192];
volatile unsigned g_pm_flow_n;

void spu_indirect_branch(spu_context* ctx) { (void)ctx; abort(); }
int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t lsa, int is_write, const uint8_t* p, uint32_t pc, uint32_t lr)
{ (void)lsa; (void)is_write; (void)p; (void)pc; (void)lr; abort(); }

static void (*s_self)(spu_context*);
static uint32_t s_entry;
static unsigned s_lookups, s_limit;
static int32_t s_reloc = 0;
void (*spu_lifted_lookup(const spu_context* ctx, uint32_t lsa))(spu_context*)
{
    /* A lookup that changes reloc_delta (refused by the guard, then repeated
     * by the resolver path) does not spend the iteration budget. */
    if (ctx->reloc_delta == s_reloc) s_lookups++;
    ((spu_context*)ctx)->reloc_delta = s_reloc;
    return lsa == s_entry && s_lookups <= s_limit ? s_self : NULL;
}

#include "cases.inc"

/* One loop run: call fn, then take each pending transfer as the drain does,
 * resolving a plain branch to fn again until the lookup budget runs out. */
static unsigned run(spu_context* c, void (*fn)(spu_context*))
{
    unsigned calls = 1;
    SPU_TRAMPOLINE_FN(c) = 0;
    fn(c);
    for (void (*tf)(spu_context*); (tf = SPU_TRAMPOLINE_FN(c)) != 0;) {
        SPU_TRAMPOLINE_FN(c) = 0;
        c->dbg_recent[c->dbg_recent_n++ & 31] = (uint32_t)c->pc & SPU_LS_MASK;
        c->steps++;
        if ((c->int_enable && (c->event_status & c->event_mask)) || tf != spu_indirect_branch) {
            SPU_TRAMPOLINE_FN(c) = tf;
            break;
        }
        c->pc = (uint32_t)c->pc & SPU_LS_MASK & ~3u;
        void (*f)(spu_context*) = spu_lifted_lookup(c, (uint32_t)c->pc);
        if (!f) { SPU_TRAMPOLINE_FN(c) = tf; break; }
        f(c);
        calls++;
    }
    return calls;
}

static uint64_t s_rng;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return (uint32_t)(s_rng >> 16);
}

#define LS_SIZE (256u * 1024u)
static uint8_t ls_a[LS_SIZE], ls_b[LS_SIZE], ls0[LS_SIZE];
static spu_context ca, cb, c0;

/* Registers: small LS offsets, floats in [-4, 4), loop counters; r32 (or any
 * register the loop branches through) starts at the entry often enough to loop. */
static void seed(const sl_case* t, unsigned s)
{
    s_rng = 0x9E3779B97F4A7C15ull ^ (s * 0x100000001B3ull) ^ t->entry;
    memset(&c0, 0, sizeof c0);
    for (unsigned i = 0; i < LS_SIZE; i += 4) {
        const uint32_t r = rnd();
        float f = (float)((int32_t)(r % 2048u) - 1024) / 256.0f;
        uint32_t w; memcpy(&w, &f, 4);
        if ((r >> 20) % 4 == 0) w = (rnd() % 0x8000u) & ~15u;
        ls0[i] = (uint8_t)(w >> 24); ls0[i + 1] = (uint8_t)(w >> 16);
        ls0[i + 2] = (uint8_t)(w >> 8); ls0[i + 3] = (uint8_t)w;
    }
    for (int r = 1; r < 128; r++)
        for (int l = 0; l < 4; l++) {
            const uint32_t k = rnd();
            switch (k % 4) {
            case 0: c0.gpr[r]._u32[l] = 0x8000u + (rnd() % 0x30000u & ~15u); break;
            case 1: { float f = (float)((int32_t)(rnd() % 2048u) - 1024) / 256.0f; memcpy(&c0.gpr[r]._u32[l], &f, 4); } break;
            case 2: c0.gpr[r]._u32[l] = rnd() % 64u; break;
            default: c0.gpr[r]._u32[l] = t->entry; break;
            }
        }
    c0.gpr[0]._u32[0] = 0x2000u;       /* link: not the entry */
    c0.steps = 7;
    c0.pc = t->entry;
    c0.drain_ret_pc = 0x1F00u;
    c0.image_id = 3;
}

static void reset(spu_context* c, uint8_t* ls, const sl_case* t, unsigned limit)
{
    *c = c0;
    memcpy(ls, ls0, LS_SIZE);
    c->ls = ls;
    s_entry = t->entry;
    s_lookups = 0;
    s_limit = limit;
}

static int same(const char* what, const sl_case* t, unsigned s)
{
    int bad = 0;
    if (memcmp(ca.gpr, cb.gpr, sizeof ca.gpr)) bad |= 1;
    if (memcmp(ls_a, ls_b, LS_SIZE)) bad |= 2;
    if (ca.pc != cb.pc || ca.steps != cb.steps || ca.dbg_recent_n != cb.dbg_recent_n ||
        memcmp(ca.dbg_recent, cb.dbg_recent, sizeof ca.dbg_recent)) bad |= 4;
    if (SPU_TRAMPOLINE_FN(&ca) != SPU_TRAMPOLINE_FN(&cb) || ca.reloc_delta != cb.reloc_delta) bad |= 8;
    if (bad) fprintf(stderr, "FAIL %s %s seed %u: mismatch mask %d\n", what, t->name, s, bad);
    if (bad && getenv("SL_DEBUG")) {
        for (int r = 0; r < 128; r++)
            if (memcmp(&ca.gpr[r], &cb.gpr[r], 16))
                fprintf(stderr, "  r%d %08x %08x\n", r, ca.gpr[r]._u32[0], cb.gpr[r]._u32[0]);
        fprintf(stderr, "  ring n %u/%u tf %p/%p\n", (unsigned)ca.dbg_recent_n, (unsigned)cb.dbg_recent_n,
                (void*)SPU_TRAMPOLINE_FN(&ca), (void*)SPU_TRAMPOLINE_FN(&cb));
    }
    return !bad;
}

static unsigned pair(const sl_case* t, unsigned s, unsigned limit, unsigned* ia, unsigned* ib)
{
    reset(&ca, ls_a, t, limit); s_self = t->orig; *ia = run(&ca, t->orig);
    reset(&cb, ls_b, t, limit); s_self = t->loop; *ib = run(&cb, t->loop);
    return same("diff", t, s);
}

#ifdef R1NJ_TEST
static double now_s(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}
/* Wall time of the looping seeds, lifted (with its drain round trips) vs the
 * native kernel. The harness lookup is a stub, so the lifted side is cheaper
 * here than in the game: a lower bound on the gain. */
static void bench(const sl_case* t)
{
    double ta = 0, tb = 0;
    unsigned iters = 0;
    for (unsigned s = 0; s < NSEEDS; s++) {
        seed(t, s);
        unsigned ia, ib;
        reset(&ca, ls_a, t, 64); s_self = t->orig;
        double t0 = now_s(); ia = run(&ca, t->orig); ta += now_s() - t0;
        if (ia < 2) continue;
        reset(&cb, ls_b, t, 64); s_self = t->loop;
        t0 = now_s(); ib = run(&cb, t->loop); tb += now_s() - t0;
        (void)ib; iters += ia;
    }
    if (iters)
        printf("  time: lifted %.1f ns/iter, native %.1f ns/iter (%.2fx), %u iterations\n",
               ta * 1e9 / iters, tb * 1e9 / iters, tb > 0 ? ta / tb : 0.0, iters);
}
#endif

int main(void)
{
    int fails = 0;
    const unsigned ncase = sizeof k_cases / sizeof k_cases[0];
#ifdef R1NJ_TEST
    g_spu_ls_rdiag = 0; g_spu_ls_wdiag = 0;
    g_r1_native_jobs = 0xFF;
    for (unsigned k = 0; k < ncase; k++) {
        /* declines: mask bit clear, or a local-store diagnostic armed */
        g_r1_native_jobs = 0;
        if (r1nj_on(0, 0)) { fprintf(stderr, "FAIL gate: mask 0 accepted\n"); fails++; }
#if SPU_LS_PROBES
        g_r1_native_jobs = 0xFF; g_spu_ls_rdiag = 1;
        if (r1nj_on(0, 0)) { fprintf(stderr, "FAIL gate: read diagnostic armed accepted\n"); fails++; }
        g_spu_ls_rdiag = 0; g_spu_ls_wdiag = -1;
        if (r1nj_on(0, 0)) { fprintf(stderr, "FAIL gate: unsettled write gate accepted\n"); fails++; }
        g_spu_ls_wdiag = 0;
#else
        /* probes compiled out (R1_CE_SPU_FAST): the gates are never settled */
        g_r1_native_jobs = 0xFF; g_spu_ls_rdiag = -1; g_spu_ls_wdiag = -1;
        if (!r1nj_on(0, 0)) { fprintf(stderr, "FAIL gate: fast build declined with probes out\n"); fails++; }
#endif
        /* mask off: the lifted body (with the self-loop guard) runs, same state */
        g_r1_native_jobs = 0; g_spu_selfloop_ce = 1;
        for (unsigned s = 0; s < 40; s++) {
            seed(&k_cases[k], s);
            unsigned ia, ib;
            fails += !pair(&k_cases[k], s, 64, &ia, &ib);
        }
        g_r1_native_jobs = 0xFF;
    }
#endif
    for (unsigned k = 0; k < ncase; k++) {
        const sl_case* t = &k_cases[k];
        unsigned looped = 0, iters = 0;
        for (unsigned s = 0; s < NSEEDS; s++) {
            seed(t, s);
            unsigned ia, ib;
            g_spu_selfloop_ce = 1;
            if (!pair(t, s, 64, &ia, &ib)) { fails++; continue; }
            /* the transformed run loops in place: one host call */
            if (ia > 1) {
                looped++; iters += ia;
                if (ib != 1) {
#ifdef R1NJ_TEST
                    /* a guard refusal mid-run (e.g. lr == entry) re-enters in both
                     * builds: the kernel must not add host calls to the lifted loop */
                    unsigned ja, jb; long long m = g_r1_native_jobs; g_r1_native_jobs = 0;
                    seed(t, s); pair(t, s, 64, &ja, &jb); g_r1_native_jobs = m;
                    if (ib == jb) continue;
#endif
                    fprintf(stderr, "FAIL %s seed %u: %u host calls\n", t->name, s, ib); fails++; }
            }
        }
        printf("%-34s sites %d: %u/%u seeds loop, %u iterations, identical\n", t->name, t->sites, looped, NSEEDS, iters);
#ifdef R1NJ_TEST
        bench(t);
#endif
        if (!looped) { fprintf(stderr, "FAIL %s: inputs never loop\n", t->name); fails++; }

        /* Refusals: each one must leave every iteration on the lifted path. */
        for (int why = 0; why < 11; why++) {
            unsigned hits = 0;
            for (unsigned s = 0; s < 40; s++) {
                seed(t, s);
                g_spu_selfloop_ce = 1;
                switch (why) {
                case 0: g_spu_selfloop_ce = 0; break;
                case 1: g_spu_direct = 0; break;
                case 2: c0.steps = 0; break;
                case 3: c0.int_enable = 1; c0.event_status = 1; c0.event_mask = 1; break;
                case 4: g_spu_stack_reset_count = 1; break;
                case 5: c0.drain_ret_pc = t->entry; break;
                case 6: c0.gpr[0]._u32[0] = t->entry; break;
                case 7: c0.policy_mode = 1; c0.gpr[0]._u32[0] = 0x2AA0u; break;
                case 8: c0.image_id = SPU_RESOLVER_ONLY_IMAGE_ID; break;
                case 9: g_spu_stack_reset_hint[(t->entry >> 2) & 1023u] = 1; break;
                case 10: c0.int_enable = 1; c0.irq_saved = 1; break;
                }
                unsigned ia, ib;
                fails += !pair(t, s, 64, &ia, &ib);
                if (getenv("SL_DEBUG") && why == 2 && s == 9)
                    fprintf(stderr, "dbg ia %u ib %u steps %llu/%llu pc %x/%x lookups %u\n", ia, ib,
                            (unsigned long long)ca.steps, (unsigned long long)cb.steps, (unsigned)ca.pc, (unsigned)cb.pc, s_lookups);
                if (why != 2 && ia > 1 && ib != ia) { fprintf(stderr, "FAIL %s refusal %d seed %u: %u vs %u calls\n", t->name, why, s, ia, ib); fails++; }
                hits += ia > 1;
                g_spu_direct = 1; g_spu_stack_reset_count = 0;
                g_spu_stack_reset_hint[(t->entry >> 2) & 1023u] = 0;
            }
            if (!hits && why != 3) { fprintf(stderr, "FAIL %s refusal %d never looped\n", t->name, why); fails++; }
        }
        /* A lookup that changes reloc_delta is refused (restored, then the
         * resolver path applies it); the state must still match. */
        for (unsigned s = 0; s < 40; s++) {
            seed(t, s); s_reloc = 0x40; g_spu_selfloop_ce = 1;
            unsigned ia, ib;
            fails += !pair(t, s, 64, &ia, &ib);
        }
        s_reloc = 0;
    }
    if (g_stub_hits) printf("stub exits: %u\n", g_stub_hits);
    if (fails) printf("selfloop: %d FAILED\n", fails);
    else printf("selfloop: all identical\n");
    return fails != 0;
}
