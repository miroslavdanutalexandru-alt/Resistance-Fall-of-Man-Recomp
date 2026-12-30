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
 *
 * R1_NATIVE_JOBS=<hex mask> (read once; default 0x107 = bits 0, 1, 2, 8; 0 = lifted only).
 * A kernel declines (nothing written, the lifted body runs) when its bit is
 * clear or a local-store diagnostic is armed (g_spu_ls_rdiag / g_spu_ls_wdiag
 * not 0: SPU_LS_WATCH, SPU_SMC_WATCH, SPU_LS_LOWREAD, SPU_WWS_PROBE, or not yet
 * settled by a lifted access). */
#ifndef R1_NATIVE_JOBS_H
#define R1_NATIVE_JOBS_H
#include "spu_context.h"

extern volatile long long g_r1_native_jobs;   /* -1 unread, else the mask */
long long r1_native_jobs_init(void);

static inline int r1nj_on(unsigned bit, const spu_context* ctx)
{
    (void)ctx;
    long long m = g_r1_native_jobs;
    if (__builtin_expect(m < 0, 0)) m = r1_native_jobs_init();
#if SPU_LS_PROBES
    return (m >> bit & 1) && g_spu_ls_rdiag == 0 && g_spu_ls_wdiag == 0;
#else
    /* R1_CE_SPU_FAST: the lifted accesses have no diagnostic gate either, and
     * nothing settles g_spu_ls_rdiag/wdiag, so only the mask decides. */
    return (int)(m >> bit & 1);
#endif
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
#endif
