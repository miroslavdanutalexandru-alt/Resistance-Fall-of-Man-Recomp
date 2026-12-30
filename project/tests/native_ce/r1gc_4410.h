/* r1g4_4410.h -- AVX2 bulk form of the R1 igGeomCullClip vertex loop
 * (jobmod 6dc227fd2bd4_e3378, loop top 0x45F0 inside 0x4410).
 *
 *   int r1gc_4410_bulk(uint8_t* ls, u128* r);
 *
 * r[n] = SPU register n (n = 0..33) as the kernel holds them at loc_000045F0,
 * AFTER the interrupt check there passed. Runs K >= 2 whole loop iterations
 * (never the terminating one: the loop condition r14 > r23 still holds after
 * the K-th) and returns K; afterwards r[2..10], r[12], r[13], r[23] and the
 * local store are exactly what K passes of the lifted body leave (the other
 * registers are not written by the loop). Returns 0 and writes nothing when it
 * declines: fewer than 2 iterations to spare, a zero stride, the loop's
 * invariant registers not the values 0x4410 sets, addresses past the local
 * store, or an output quadword overlapping anything the loop reads. The caller
 * then goes on at the loop top as usual (it reruns the interrupt check, which
 * cannot change: the loop has no channel ops).
 *
 * Iterations 1..K-1: the input stream (three big-endian halfwords per step,
 * with the rotqby wrap inside the quadword) gathered first, then the 4x4
 * transform two iterations per ymm with the CE helpers' own lane rules
 * (spu__x8_* on AVX2: exact path, or the g_spu_float_rz native-RZ path), then
 * clip codes and both stores in program order. Iteration K is the lifted body
 * with the CE helpers, so the temporaries r2..r9 come out bit for bit.
 * Needs spu_context.h + spu_helpers.h (AVX2 branch) included first.
 * Peer copy (session 57f336aa) with an r1g4_ helper prefix; the generator calls
 * it at loc_000045F0 (pick 4410:10:r1gc_4410_bulk@45F0). */
#ifndef R1GC_4410_H
#define R1GC_4410_H
#include <immintrin.h>
#include <stdint.h>
#include <string.h>
#if !defined(__AVX2__) || defined(SPU_SCALAR_HELPERS)
#error "r1g4_4410.h needs the AVX2 spu_helpers.h branch"
#endif

#define R1G4_CHUNK 256u

static inline __attribute__((always_inline)) u128 r1g4_ld(const uint8_t* ls, uint32_t lsa)
{
    const __m128i bs = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    u128 v;
    _mm_storeu_si128((__m128i*)v._u8,
        _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)&ls[lsa & SPU_LS_MASK & ~0xFu]), bs));
    return v;
}
static inline __attribute__((always_inline)) void r1g4_st_x(uint8_t* ls, uint32_t lsa, __m128i v)
{
    const __m128i bs = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    _mm_storeu_si128((__m128i*)&ls[lsa & SPU_LS_MASK & ~0xFu], _mm_shuffle_epi8(v, bs));
}
static inline __attribute__((always_inline)) __m128i r1g4_x(u128 a) { return _mm_loadu_si128((const __m128i*)a._u8); }
static inline __attribute__((always_inline)) u128 r1g4_u(__m128i v) { u128 r; _mm_storeu_si128((__m128i*)r._u8, v); return r; }

/* ---- 8-lane forms of the CE AVX2 float helpers (lane for lane the same) ---- */
static inline __attribute__((always_inline)) __m256i r1g4_plain0(__m256i x)
{
    const __m256i t = _mm256_slli_epi32(x, 1), e = _mm256_srli_epi32(t, 24);
    return _mm256_or_si256(_mm256_and_si256(_mm256_cmpgt_epi32(e, _mm256_setzero_si256()),
                                            _mm256_cmpgt_epi32(_mm256_set1_epi32(255), e)),
                           _mm256_cmpeq_epi32(t, _mm256_setzero_si256()));
}
static inline __attribute__((always_inline)) __m256i r1g4_zero(__m256i x)
{ return _mm256_cmpeq_epi32(_mm256_slli_epi32(x, 1), _mm256_setzero_si256()); }
static inline __attribute__((always_inline)) __m256i r1g4_bexp(__m256i x)
{ return _mm256_srli_epi32(_mm256_slli_epi32(x, 1), 24); }
static inline __attribute__((always_inline)) __m256d r1g4_wlo(__m256i x)
{ return _mm256_cvtps_pd(_mm_castsi128_ps(_mm256_castsi256_si128(x))); }
static inline __attribute__((always_inline)) __m256d r1g4_whi(__m256i x)
{ return _mm256_cvtps_pd(_mm_castsi128_ps(_mm256_extracti128_si256(x, 1))); }
/* spu__x8_trunc0 on both halves */
static inline __attribute__((always_inline)) __m256i r1g4_trunc(__m256d lo, __m256d hi, __m256i* ok,
                                                                const __m256d* elo, const __m256d* ehi)
{
    __m128i ol, oh, zl, zh;
    const __m128i rl = spu__x8_trunc0(lo, &ol, &zl, elo), rh = spu__x8_trunc0(hi, &oh, &zh, ehi);
    *ok = _mm256_set_m128i(oh, ol);
    return _mm256_set_m128i(rh, rl);
}
static __attribute__((noinline, cold)) __m256i r1g4_fix(__m256i r, __m256i ok, __m256i a, __m256i b, __m256i c, int op)
{
    uint32_t rr[8], aa[8], bb[8], cc[8];
    const int m = _mm256_movemask_ps(_mm256_castsi256_ps(ok));
    _mm256_storeu_si256((__m256i*)rr, r); _mm256_storeu_si256((__m256i*)aa, a);
    _mm256_storeu_si256((__m256i*)bb, b); _mm256_storeu_si256((__m256i*)cc, c);
    for (int i = 0; i < 8; i++)
        if (!(m >> i & 1))
            rr[i] = op == 0 ? spu__fa_any(aa[i], bb[i]) : op == 1 ? spu__fm_any(aa[i], bb[i])
                            : spu__fma_any(aa[i], bb[i], cc[i], 0, 0);
    return _mm256_loadu_si256((const __m256i*)rr);
}
static inline __attribute__((always_inline)) __m256i r1g4_done(__m256i r, __m256i ok, __m256i a, __m256i b, __m256i c, int op)
{
    return _mm256_movemask_ps(_mm256_castsi256_ps(ok)) == 0xFF ? r : r1g4_fix(r, ok, a, b, c, op);
}
/* exact (g_spu_float_rz == 0): spu__x8_fm / spu__x8_fma / spu__x8_fa */
static inline __attribute__((always_inline)) __m256i r1g4_fm(__m256i x, __m256i y)
{
    __m256i ok;
    const __m256i r = r1g4_trunc(_mm256_mul_pd(r1g4_wlo(x), r1g4_wlo(y)), _mm256_mul_pd(r1g4_whi(x), r1g4_whi(y)),
                                 &ok, NULL, NULL);
    ok = _mm256_and_si256(ok, _mm256_and_si256(r1g4_plain0(x), r1g4_plain0(y)));
    return r1g4_done(r, ok, x, y, y, 1);
}
static inline __attribute__((always_inline)) void r1g4_twosum(__m256d p, __m256d zz, __m256d* s, __m256d* e)
{
    const __m256d sum = _mm256_add_pd(p, zz), bb = _mm256_sub_pd(sum, p);
    *s = sum;
    *e = _mm256_add_pd(_mm256_sub_pd(p, _mm256_sub_pd(sum, bb)), _mm256_sub_pd(zz, bb));
}
static inline __attribute__((always_inline)) __m256i r1g4_fma(__m256i x, __m256i y, __m256i z)
{
    __m256d sl, sh, el, eh;
    r1g4_twosum(_mm256_mul_pd(r1g4_wlo(x), r1g4_wlo(y)), r1g4_wlo(z), &sl, &el);
    r1g4_twosum(_mm256_mul_pd(r1g4_whi(x), r1g4_whi(y)), r1g4_whi(z), &sh, &eh);
    __m256i ok;
    const __m256i r = r1g4_trunc(sl, sh, &ok, &el, &eh);
    ok = _mm256_and_si256(ok, _mm256_and_si256(_mm256_and_si256(r1g4_plain0(x), r1g4_plain0(y)), r1g4_plain0(z)));
    return r1g4_done(r, ok, x, y, z, 2);
}
static inline __attribute__((always_inline)) __m256i r1g4_fa(__m256i x, __m256i y)
{
    const __m256i d = _mm256_abs_epi32(_mm256_sub_epi32(r1g4_bexp(x), r1g4_bexp(y)));
    const __m256i gap = _mm256_cmpgt_epi32(_mm256_set1_epi32(30), d);
    const __m256i pre = _mm256_and_si256(_mm256_and_si256(r1g4_plain0(x), r1g4_plain0(y)),
                                         _mm256_or_si256(gap, _mm256_or_si256(r1g4_zero(x), r1g4_zero(y))));
    __m256i ok;
    const __m256i r = r1g4_trunc(_mm256_add_pd(r1g4_wlo(x), r1g4_wlo(y)), _mm256_add_pd(r1g4_whi(x), r1g4_whi(y)),
                                 &ok, NULL, NULL);
    ok = _mm256_and_si256(ok, pre);
    return r1g4_done(r, ok, x, y, y, 0);
}
/* native RZ (g_spu_float_rz != 0): spu__x8_rz_fm / rz_fma / rz_fa */
static inline __attribute__((always_inline)) __m256i r1g4_inrange(__m256i s)
{ return _mm256_cmpgt_epi32(_mm256_set1_epi32(0x7F7FFFFF), _mm256_and_si256(s, _mm256_set1_epi32(0x7FFFFFFF))); }
static inline __attribute__((always_inline)) __m256i r1g4_flush(__m256i r)
{
    const __m256i z = _mm256_cmpeq_epi32(_mm256_and_si256(r, _mm256_set1_epi32(0x7F800000)), _mm256_setzero_si256());
    return _mm256_andnot_si256(z, r);
}
static inline __attribute__((always_inline)) __m256 r1g4_f(__m256i v) { return _mm256_castsi256_ps(v); }
static inline __attribute__((always_inline)) __m256i r1g4_rz_fm(__m256i x, __m256i y)
{
    const __m256i s = _mm256_castps_si256(_mm256_mul_ps(r1g4_f(x), r1g4_f(y)));
    return r1g4_done(r1g4_flush(s), r1g4_inrange(s), x, y, y, 1);
}
static inline __attribute__((always_inline)) __m256i r1g4_rz_fma(__m256i x, __m256i y, __m256i z)
{
#if defined(__FMA__)
    const __m256i s = _mm256_castps_si256(_mm256_fmadd_ps(r1g4_f(x), r1g4_f(y), r1g4_f(z)));
#else
    const __m128 lo = _mm256_cvtpd_ps(_mm256_add_pd(_mm256_mul_pd(r1g4_wlo(x), r1g4_wlo(y)), r1g4_wlo(z)));
    const __m128 hi = _mm256_cvtpd_ps(_mm256_add_pd(_mm256_mul_pd(r1g4_whi(x), r1g4_whi(y)), r1g4_whi(z)));
    const __m256i s = _mm256_castps_si256(_mm256_set_m128(hi, lo));
#endif
    return r1g4_done(r1g4_flush(s), r1g4_inrange(s), x, y, z, 2);
}
static inline __attribute__((always_inline)) __m256i r1g4_rz_fa(__m256i x, __m256i y)
{
    const __m256i s = _mm256_castps_si256(_mm256_add_ps(r1g4_f(x), r1g4_f(y)));
    return r1g4_done(r1g4_flush(s), r1g4_inrange(s), x, y, y, 0);
}

/* the gather of one step: {s16 LS16[A], s16 LS16[A+2], s16 LS16[A+4], 1} as csflt(., 155)
 * (exact: 16-bit integers), each halfword's second byte wrapping inside its quadword as the
 * rotqby does */
static inline __attribute__((always_inline)) uint32_t r1g4_h(const uint8_t* ls, uint32_t a)
{
    const uint32_t q = a & ~0xFu;
    return (uint32_t)(int32_t)(int16_t)(uint16_t)(ls[q + (a & 15)] << 8 | ls[q + ((a + 1) & 15)]);
}

static inline __attribute__((always_inline)) int r1g4_ovl(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1)
{ return a0 < b1 && b0 < a1; }   /* [a0,a1) and [b0,b1) intersect */

/* one lifted pass of 0x45F0 (after the interrupt check) on r[] with the CE helpers */
static inline void r1g4_4410_step(uint8_t* ls, u128* r)
{
    u128 r2, r3, r4, r5, r6, r7, r8, r9;
    u128 r10 = r[10], r11 = r[11], r12 = r[12], r13 = r[13], r14 = r[14], r15 = r[15], r16 = r[16], r17 = r[17];
    u128 r18 = r[18], r19 = r[19], r20 = r[20], r21 = r[21], r22 = r[22], r23 = r[23], r24 = r[24], r25 = r[25];
    u128 r26 = r[26], r27 = r[27], r28 = r[28], r29 = r[29], r30 = r[30];
    r6 = spu_ori(r10, 0);
    r3 = spu_rotqbyi(r10, 4);
    r2 = spu_ai(r20, 13);
    r7 = r1g4_ld(ls, r26._u32[0] + r20._u32[0]);
    r6 = spu_shufb(r6, r6, r11);
    r5 = spu_rotqbyi(r10, 8);
    r3 = spu_shufb(r3, r3, r11);
    r4 = spu_rotqbyi(r10, 12);
    r6 = spu_fm(r17, r6);
    r5 = spu_shufb(r5, r5, r11);
    r3 = spu_fm(r16, r3);
    r2 = spu_rotqby(r7, r2);
    r4 = spu_shufb(r4, r4, r11);
    r5 = spu_fma(r15, r5, r6);
    r2 = spu_andi(r2, 255);
    r4 = spu_fma(r22, r4, r3);
    r23 = spu_a(r23, r2);
    r7 = spu_a(r23, r19);
    r6 = r1g4_ld(ls, r23._u32[0] + 0x0);
    r2 = spu_ai(r23, 14);
    r9 = r1g4_ld(ls, r23._u32[0] + r18._u32[0]);
    r7 = spu_ai(r7, 14);
    r5 = spu_fa(r5, r4);
    r4 = r1g4_ld(ls, r23._u32[0] + r19._u32[0]);
    r3 = spu_a(r23, r18);
    r8 = spu_clgt(r14, r23);
    r3 = spu_ai(r3, 14);
    r6 = spu_rotqby(r6, r2);
    r3 = spu_rotqby(r9, r3);
    r2 = spu_fcgt(r30, r5);
    r7 = spu_rotqby(r4, r7);
    r4 = r1g4_ld(ls, 0x7A80);
    r2 = spu_gb(r2);
    r7 = spu_shufb(r7, r6, r29);
    r2 = spu_shli(r2, 4);
    r4 = spu_fcgt(r5, r4);
    r3 = spu_shufb(r3, r7, r27);
    r4 = spu_gb(r4);
    r3 = spu_shufb(r21, r3, r24);
    r2 = spu_or(r2, r4);
    r2 = spu_or(r2, r28);
    r3 = spu_xshw(r3);
    r5 = spu_shufb(r5, r2, r25);
    r1g4_st_x(ls, r13._u32[0], r1g4_x(r5));
    r13 = spu_ai(r13, 16);
    r1g4_st_x(ls, r12._u32[0], r1g4_x(r10));
    r10 = spu_csflt(r3, 155);
    r12 = spu_ai(r12, 16);
    r[2] = r2; r[3] = r3; r[4] = r4; r[5] = r5; r[6] = r6; r[7] = r7; r[8] = r8; r[9] = r9;
    r[10] = r10; r[12] = r12; r[13] = r13; r[23] = r23;
}

static inline int r1g4_eq(u128 a, u128 b) { return memcmp(&a, &b, 16) == 0; }

#ifdef R1NJ_TEST
extern unsigned long long g_r1gc_4410_iters;
#endif
static inline int r1gc_4410_bulk_(uint8_t* ls, u128* r);
static inline int r1gc_4410_bulk(uint8_t* ls, u128* r)
{
    R1NJ_STAT(b44_calls, 1);
    if (R1GC_OFF) return 0;
    const int k = r1gc_4410_bulk_(ls, r);
    R1NJ_STAT(b44_runs, k != 0);
    R1NJ_STAT(b44_iters, (unsigned)k);
#ifdef R1NJ_TEST
    R1GC_COUNT(g_r1gc_4410_iters, (unsigned)k);
#endif
    return k;
}
static inline int r1gc_4410_bulk_(uint8_t* ls, u128* r)
{
    /* invariants 0x4410 sets before the loop (the bulk form hard-codes what they select) */
    if (!r1g4_eq(r[11], spu_ila(0x10203)) || !r1g4_eq(r[20], spu_il(13)) || !r1g4_eq(r[19], spu_il(2)) ||
        !r1g4_eq(r[18], spu_il(4)) || !r1g4_eq(r[21], spu_il(1)))
        return 0;
    {
        const u128 z = spu_il(0);
        if (!r1g4_eq(r[29], spu_chd(z, 6)) || !r1g4_eq(r[27], spu_chd(z, 10)) || !r1g4_eq(r[24], spu_chd(z, 14)))
            return 0;
    }
    const uint32_t sq = (r[26]._u32[0] + 13u) & SPU_LS_MASK & ~0xFu;   /* stride quadword */
    const uint32_t s = ls[sq + 13];
    if (s == 0) return 0;
    const uint32_t r23 = r[23]._u32[0], end = r[14]._u32[0];
    if (end <= r23) return 0;
    /* steps after which the loop still continues: n >= 1 with r23 + n*s < end */
    uint64_t cont = ((uint64_t)end - r23 + s - 1) / s - 1;
    if (cont < 2) return 0;
    const uint32_t K = cont > R1G4_CHUNK ? R1G4_CHUNK : (uint32_t)cont;
    const uint32_t F = K - 1;                                            /* fast steps */
    const uint32_t q13 = r[13]._u32[0], q12 = r[12]._u32[0];
    if ((uint64_t)r23 + (uint64_t)K * s + 32 > SPU_LS_SIZE ||
        (uint64_t)(q13 & ~0xFu) + 16ull * K > SPU_LS_SIZE || (uint64_t)(q12 & ~0xFu) + 16ull * K > SPU_LS_SIZE)
        return 0;
    {
        const uint32_t l0 = (r23 + s) & ~0xFu, l1 = ((r23 + F * s + 4) & ~0xFu) + 16;
        const uint32_t a0 = q13 & ~0xFu, a1 = a0 + 16 * F, b0 = q12 & ~0xFu, b1 = b0 + 16 * F;
        if (r1g4_ovl(a0, a1, l0, l1) || r1g4_ovl(b0, b1, l0, l1) ||
            r1g4_ovl(a0, a1, 0x7A80, 0x7A90) || r1g4_ovl(b0, b1, 0x7A80, 0x7A90) ||
            r1g4_ovl(a0, a1, sq, sq + 16) || r1g4_ovl(b0, b1, sq, sq + 16))
            return 0;
    }
#ifdef SPU__X8_FA   /* runtimes with the SPU_FLOAT_RZ option */
    const int rz = g_spu_float_rz;
#else
    const int rz = 0;
#endif
    /* R[i]: r10 entering step i+1 (R[0] the current one) */
    __attribute__((aligned(32))) uint32_t R[(R1G4_CHUNK + 2) * 4];
    __attribute__((aligned(32))) uint32_t X[(R1G4_CHUNK + 2) * 4];
    _mm_storeu_si128((__m128i*)R, r1g4_x(r[10]));
    {
        uint32_t a = r23;
        for (uint32_t i = 1; i <= F; i++) {
            a += s;
            const __m128i v = _mm_setr_epi32((int)r1g4_h(ls, a), (int)r1g4_h(ls, a + 2), (int)r1g4_h(ls, a + 4), 1);
            _mm_storeu_si128((__m128i*)&R[i * 4], _mm_castps_si128(_mm_cvtepi32_ps(v)));
        }
    }
    /* transform of R[0..F-1], two steps per ymm */
    {
        const __m256i m17 = _mm256_broadcastsi128_si256(r1g4_x(r[17])), m16 = _mm256_broadcastsi128_si256(r1g4_x(r[16]));
        const __m256i m15 = _mm256_broadcastsi128_si256(r1g4_x(r[15])), m22 = _mm256_broadcastsi128_si256(r1g4_x(r[22]));
        const __m256i i0 = _mm256_setr_epi32(0, 0, 0, 0, 4, 4, 4, 4), i1 = _mm256_setr_epi32(1, 1, 1, 1, 5, 5, 5, 5);
        const __m256i i2 = _mm256_setr_epi32(2, 2, 2, 2, 6, 6, 6, 6), i3 = _mm256_setr_epi32(3, 3, 3, 3, 7, 7, 7, 7);
        for (uint32_t i = 0; i < F; i += 2) {
            if (i + 1 >= F) memcpy(&R[(i + 1) * 4], &R[i * 4], 16);       /* odd tail: lanes 4-7 a copy */
            const __m256i v = _mm256_loadu_si256((const __m256i*)&R[i * 4]);
            const __m256i s0 = _mm256_permutevar8x32_epi32(v, i0), s1 = _mm256_permutevar8x32_epi32(v, i1);
            const __m256i s2 = _mm256_permutevar8x32_epi32(v, i2), s3 = _mm256_permutevar8x32_epi32(v, i3);
            __m256i o;
            if (rz) {
                const __m256i a = r1g4_rz_fm(m17, s0), b = r1g4_rz_fm(m16, s1);
                o = r1g4_rz_fa(r1g4_rz_fma(m15, s2, a), r1g4_rz_fma(m22, s3, b));
            } else {
                const __m256i a = r1g4_fm(m17, s0), b = r1g4_fm(m16, s1);
                o = r1g4_fa(r1g4_fma(m15, s2, a), r1g4_fma(m22, s3, b));
            }
            _mm256_storeu_si256((__m256i*)&X[i * 4], o);
        }
        if (F & 1) {   /* restore R[F] (the copy above overwrote it) */
            uint32_t a = r23 + F * s;
            const __m128i v = _mm_setr_epi32((int)r1g4_h(ls, a), (int)r1g4_h(ls, a + 2), (int)r1g4_h(ls, a + 4), 1);
            _mm_storeu_si128((__m128i*)&R[F * 4], _mm_castps_si128(_mm_cvtepi32_ps(v)));
        }
    }
    /* clip codes and stores, in program order */
    {
        static const uint8_t rev[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
        const __m128i nk = spu__sse_key(r1g4_x(r[30])), fk = spu__sse_key(r1g4_x(r1g4_ld(ls, 0x7A80)));
        const u128 c28 = r[28], c25 = r[25];
        uint32_t a13 = q13, a12 = q12;
        for (uint32_t i = 0; i < F; i++) {
            const __m128i x = _mm_loadu_si128((const __m128i*)&X[i * 4]), xk = spu__sse_key(x);
            const unsigned g1 = rev[_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(nk, xk)))];
            const unsigned g2 = rev[_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpgt_epi32(xk, fk)))];
            u128 c = c28;
            c._u32[0] |= g1 << 4 | g2;
            r1g4_st_x(ls, a13, r1g4_x(spu_shufb(r1g4_u(x), c, c25)));
            r1g4_st_x(ls, a12, _mm_loadu_si128((const __m128i*)&R[i * 4]));
            a13 += 16; a12 += 16;
        }
    }
    {
        const uint32_t q = sq;
        const uint32_t d[4] = {ls[q + 13], ls[q + 1], ls[q + 5], ls[q + 9]};
        for (int w = 0; w < 4; w++) {
            r[23]._u32[w] += F * d[w];
            r[13]._u32[w] += 16u * F;
            r[12]._u32[w] += 16u * F;
        }
        r[10] = r1g4_u(_mm_loadu_si128((const __m128i*)&R[F * 4]));
    }
    r1g4_4410_step(ls, r);
    return (int)K;
}
#endif
