/* R1 native SPU job kernels (tools/r1_native_jobs.py) for CE plain relifts.
 *
 * The generated kernel NAME_r1nj runs a picked self-looping job function with
 * its SPU registers in locals for the whole loop (same op helpers in the same
 * order, so the same results), the local store through the hoisted base, and
 * the tested self-loop guard (ce_spu_selfloop.h) between iterations. Registers
 * are written back once, at exit, before the lifted exit.
 *
 * Kernels (bit = R1_NATIVE_JOBS mask bit):
 *   0  jobmod eC080 0x12940  4-lane biquad IIR, software pipelined (York hot)
 *   1  jobmod eC080 0x12200  fixed-point resampler, linear interpolation
 *   2  jobmod eC400 0x12F40  the 0x12940 filter in eC400 (York hot)
 *   3..7 jobmod eC080 0x11F80 / 0x12700 / 0x12780 / 0x12BC0 / 0x12F98
 *        (smaller loops of the same job)
 *   8  jobmod eC400 0x0CC78  biquad over a block, direct-goto loop (goto kind:
 *      also declines while SPU interrupts are enabled)
 *   9  jobmod 6dc2 e3378 0x042C8  igGeomCullClip triangle cull loop (flow kind:
 *      the 0x42C4 forwarder hop runs in place while SPU_DIRECT would tail-call;
 *      r1gc_42C8.h runs the looping iterations 4 triangles per float op first)
 *   10 jobmod 6dc2 e3378 0x04410  igGeomCullClip vertex transform/clip-code loop
 *      (flow kind; label interrupt checks and SPU_RET exits kept; r1gc_4410.h
 *      runs up to 256 iterations per pass after the check at 0x45F0)
 *   11 jobmod 96bc e9B0 0x04650  RenderMatsUpdate matrix loop, LS->LS only
 *      (flow kind; the lift has no interrupt check at the loop label)
 *
 * R1_NATIVE_JOBS=<hex mask> (read once; default 0x107 = bits 0, 1, 2, 8; 0x707 adds 9 + 10, no York gain yet; 0x907 adds 11, not benched; 0 = lifted only).
 * A kernel declines (nothing written, the lifted body runs) when its bit is
 * clear or a local-store diagnostic is armed (g_spu_ls_rdiag / g_spu_ls_wdiag
 * not 0: SPU_LS_WATCH, SPU_SMC_WATCH, SPU_LS_LOWREAD, SPU_WWS_PROBE, or not yet
 * settled by a lifted access).
 * R1_NJ_STATS (r1nj_stats.h; on under RFOM_BENCH) counts native vs lifted
 * entries per bit and the bulk passes for the benchmark summary. */
#ifndef R1_NATIVE_JOBS_H
#define R1_NATIVE_JOBS_H
#include "spu_context.h"

extern volatile long long g_r1_native_jobs;   /* -1 unread, else the mask */
long long r1_native_jobs_init(void);

/* R1_NJ_STATS counters (r1nj_stats.h); the fixtures (R1NJ_TEST) count nothing. */
#ifndef R1NJ_TEST
#include "r1nj_stats.h"
#define R1NJ_STATS_ON() __builtin_expect(g_r1_native_jobs >> R1NJ_STATS_BIT & 1, 0)
#define R1NJ_STAT(f, n) do { if (R1NJ_STATS_ON()) r1nj_sp()->f += (n); } while (0)
#else
#define R1NJ_STAT(f, n) ((void)0)
#endif

static inline int r1nj_on(unsigned bit, const spu_context* ctx)
{
    (void)ctx;
    long long m = g_r1_native_jobs;
    if (__builtin_expect(m < 0, 0)) m = r1_native_jobs_init();
#if SPU_LS_PROBES
    const int on = (m >> bit & 1) && g_spu_ls_rdiag == 0 && g_spu_ls_wdiag == 0;
#else
    /* R1_CE_SPU_FAST: the lifted accesses have no diagnostic gate either, and
     * nothing settles g_spu_ls_rdiag/wdiag, so only the mask decides. */
    const int on = (int)(m >> bit & 1);
#endif
#ifndef R1NJ_TEST
    if (__builtin_expect(m >> R1NJ_STATS_BIT & 1, 0)) {
        r1nj_stats* p = r1nj_sp();
        if (on) p->nat[bit & 15]++; else p->lift[bit & 15]++;
        if (bit == 9) p->img9 = ctx->resident_ovl;
        else if (bit == 10) p->img10 = ctx->resident_ovl;
    }
#endif
    return on;
}

/* spu_ls_read128 / spu_ls_write128 without the diagnostic gate (declined above):
 * the quadword at lsa & SPU_LS_MASK & ~15, each 32-bit word byte-swapped. */
#if SPU_LS_VEC
static inline u128 r1nj_ld(const uint8_t* ls, uint32_t lsa)
{
    u128 v;
    _mm_storeu_si128((__m128i*)v._u8,
        spu_ls_bswap_words(_mm_loadu_si128((const __m128i*)&ls[lsa & SPU_LS_MASK & ~0xFu])));
    return v;
}
static inline void r1nj_st(uint8_t* ls, uint32_t lsa, u128 val)
{
    _mm_storeu_si128((__m128i*)&ls[lsa & SPU_LS_MASK & ~0xFu],
        spu_ls_bswap_words(_mm_loadu_si128((const __m128i*)val._u8)));
}
#else
#define r1nj_ld(ls, lsa) spu_ls_read128_h((ls), 0, ctx, (lsa))
#define r1nj_st(ls, lsa, v) spu_ls_write128_h((ls), 0, ctx, (lsa), (v))
#endif

/* Lane 0 (preferred slot) of a register local as a vector extract, so clang
 * keeps the local in one xmm instead of splitting the union. */
#define R1NJ_W0(v) ((uint32_t)_mm_cvtsi128_si32(_mm_loadu_si128((const __m128i*)(v)._u8)))

/* Flow kind: would SPU_DIRECT(ctx, pc, F) tail-call F (spu_context.h, same
 * predicate)? Without tail calls every SPU_DIRECT goes through the drain loop,
 * so the kernel never loops through a forwarder in place. */
#ifdef SPU_DIRECT_TAILCALLS
static inline int r1nj_direct(const spu_context* ctx, uint32_t pc)
{
    return g_spu_direct > 0 && (pc & SPU_LS_MASK) && ctx->steps &&
           !g_spu_stack_reset_hint[(pc >> 2) & 1023u] &&
           !(ctx->int_enable && (ctx->event_status & ctx->event_mask));
}
#define R1NJ_TAIL(call) __attribute__((musttail)) return call
#else
static inline int r1nj_direct(const spu_context* ctx, uint32_t pc) { (void)ctx; (void)pc; return 0; }
#define R1NJ_TAIL(call) do { call; return; } while (0)
#endif

#include "r1gc_42C8.h"
#if defined(__AVX2__) && !defined(SPU_SCALAR_HELPERS)
#include "r1gc_4410.h"
#else
static inline int r1gc_4410_bulk(uint8_t* ls, u128* r) { (void)ls; (void)r; return 0; }
#endif
#endif
