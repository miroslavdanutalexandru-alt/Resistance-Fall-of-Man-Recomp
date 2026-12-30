/* igGeomCullClip (jobmod 6dc2 e3378) 0x42C8 triangle cull: native bulk pass.
 *
 * The SPU loop is software pipelined. Iteration j stores the u16 index triple
 * of triangle j (r15/r18/r19, read last iteration) at r9, r9+r22, r9+r21.
 * It advances each word of r9 by 6 when that triangle is kept, then reads
 * triangle j+1's indices at r11, rebases them by the u16 at r17+r32, and
 * loads its three 16-byte vertices from r29 into r4/r13/r14. A triangle is
 * kept when the word-rotated mask (fcgt(z * r31, r35) | r30) &
 * ceq(v0 & v1 & v2, r33) is not 0, where z = d1x*d2y - d1y*d2x.
 *
 * r1gc_42C8_bulk runs the iterations that loop back (r11 + 6 <= r28) before
 * the generated kernel. It works in blocks:
 *   - gathers the block's indices and vertices;
 *   - computes the cross-product z of 4 triangles per CE float helper call.
 *     The helpers are lane-wise, so the result is the same as the SPU lane-0
 *     path. Sign and compare follow the same steps.
 *   - commits in order: the u16 stores, then the r9 advance.
 * A read that one of the block's earlier stores (or its own) could have
 * changed stops the pass there. Stores sit below the reads during in-place
 * compaction, so that pass runs through. Only the loop-carried registers are
 * left (r4, r9, r11, r13, r14, r15, r18, r19). The generated kernel then runs
 * at least the exiting iteration, which rewrites every temporary.
 * Runs only when the generated loop would hop in place (r1nj_direct on both
 * hops) and r26 / r34 hold the job's swizzle constants (LS 0x74C0 / 0x7560).
 * Otherwise nothing is touched. */
#ifndef R1GC_42C8_H
#define R1GC_42C8_H

#ifdef R1NJ_TEST
extern unsigned long long g_r1gc_42C8_iters, g_r1gc_42C8_stops;
extern int g_r1gc_off;   /* bench: the generated kernel alone */
#define R1GC_COUNT(v, n) ((v) += (n))
#define R1GC_OFF g_r1gc_off
#else
#define R1GC_COUNT(v, n) ((void)0)
#define R1GC_OFF 0
#endif

#define R1GC_42C8_B 16

/* Word 0 of rotqby(ld(qa), a + 14): the u16 at a (preferred halfword) and the
 * one before it, both wrapping inside the quadword at qa. */
static inline uint32_t r1gc_w0rot(const uint8_t* ls, uint32_t qa, uint32_t a)
{
    const uint8_t* q = ls + (qa & SPU_LS_MASK & ~15u);
    return (uint32_t)q[(a + 14) & 15] << 24 | (uint32_t)q[(a + 15) & 15] << 16 |
           (uint32_t)q[a & 15] << 8 | q[(a + 1) & 15];
}
/* sfh word 0: w - b per halfword */
static inline uint32_t r1gc_sfh0(uint32_t w, uint32_t b)
{
    return ((w >> 16) - (b >> 16)) << 16 | ((w - b) & 0xFFFFu);
}
/* Does a read byte of quadword qa (offset (a + k) & 15) fall in [lo, hi)? */
static inline int r1gc_hit_b(uint32_t qa, uint32_t a, int k, uint32_t lo, uint32_t hi)
{
    const uint32_t p = (qa & SPU_LS_MASK & ~15u) + ((a + (uint32_t)k) & 15u);
    return p >= lo && p < hi;
}
static inline int r1gc_hit_w0rot(uint32_t qa, uint32_t a, int hw0, uint32_t lo, uint32_t hi)
{
    return r1gc_hit_b(qa, a, 0, lo, hi) || r1gc_hit_b(qa, a, 1, lo, hi) ||
           (hw0 && (r1gc_hit_b(qa, a, 14, lo, hi) || r1gc_hit_b(qa, a, 15, lo, hi)));
}
static inline int r1gc_hit_q(uint32_t va, uint32_t lo, uint32_t hi)
{
    const uint32_t p = va & SPU_LS_MASK & ~15u;
    return p < hi && p + 16u > lo;
}
static inline __m128i r1gc_v(u128 v) { return _mm_loadu_si128((const __m128i*)v._u8); }
static inline u128 r1gc_u(__m128i v) { u128 r; _mm_storeu_si128((__m128i*)r._u8, v); return r; }

static inline void r1gc_42C8_bulk(spu_context* ctx)
{
    const uint32_t r11w = ctx->gpr[11]._u32[0], r28w = ctx->gpr[28]._u32[0];
    R1NJ_STAT(b42_calls, 1);
    if ((uint64_t)r11w + 6u > r28w) { R1NJ_STAT(b42_decl[0], 1); return; }
    uint32_t left = (r28w - r11w - 6u) / 6u + 1u;   /* looping iterations */
    if (left < 4u) { R1NJ_STAT(b42_decl[0], 1); return; }
    if (R1GC_OFF) { R1NJ_STAT(b42_decl[4], 1); return; }
    const u128* g = ctx->gpr;
    if (g[26]._u32[0] != 0x04050607u || g[26]._u32[1] != 0x08090A0Bu ||
        g[26]._u32[2] != 0x00010203u || g[26]._u32[3] != 0x00010203u ||
        g[34]._u32[0] != 0x08090A0Bu || g[34]._u32[1] != 0x08090A0Bu ||
        g[34]._u32[2] != 0x08090A0Bu || g[34]._u32[3] != 0x08090A0Bu)
        { R1NJ_STAT(b42_decl[1], 1); return; }
    if (!r1nj_direct(ctx, 0x42C4u) || !r1nj_direct(ctx, 0x42C8u)) { R1NJ_STAT(b42_decl[2], 1); return; }

    uint8_t* const ls = ctx->ls;
    const uint32_t r22w = g[22]._u32[0], r21w = g[21]._u32[0], r32w = g[32]._u32[0];
    const uint32_t r27w = g[27]._u32[0], r29w = g[29]._u32[0], bq = g[17]._u32[0] + r32w;
    const int hw0 = (r27w & 0xFFFF0000u) != 0;
    const __m128i r30 = r1gc_v(g[30]), r33 = r1gc_v(g[33]);
    u128 s31, s35;
    for (int l = 0; l < 4; l++) { s31._u32[l] = g[31]._u32[2]; s35._u32[l] = g[35]._u32[2]; }

    __m128i r9 = r1gc_v(g[9]);
    __m128i v0 = r1gc_v(g[4]), v1 = r1gc_v(g[13]), v2 = r1gc_v(g[14]);
    uint32_t w15 = g[15]._u32[0], w18 = g[18]._u32[0], w19 = g[19]._u32[0];
    uint32_t r11 = r11w, done = 0;

    __m128i V0[R1GC_42C8_B + 1], V1[R1GC_42C8_B + 1], V2[R1GC_42C8_B + 1];
    uint32_t I15[R1GC_42C8_B + 1], I18[R1GC_42C8_B + 1], I19[R1GC_42C8_B + 1];
    uint32_t A0[R1GC_42C8_B], A1[R1GC_42C8_B], A2[R1GC_42C8_B];
    uint32_t Q0[R1GC_42C8_B], Q1[R1GC_42C8_B], Q2[R1GC_42C8_B];
    uint32_t keep[R1GC_42C8_B + 3];

    while (left) {
        const uint32_t nb = left < R1GC_42C8_B ? left : R1GC_42C8_B;
        V0[0] = v0; V1[0] = v1; V2[0] = v2;
        I15[0] = w15; I18[0] = w18; I19[0] = w19;
        /* gather: iteration j reads triangle j+1 */
        const uint32_t wb = r1gc_w0rot(ls, bq, r32w);
        for (uint32_t j = 0; j < nb; j++) {
            const uint32_t a = r11 + 6u * j;
            const uint32_t i15 = r1gc_w0rot(ls, a, a);
            const uint32_t i18 = r1gc_w0rot(ls, a + r22w, a + r22w);
            const uint32_t i19 = r1gc_w0rot(ls, a + r21w, a + r21w);
            A0[j] = a;
            Q0[j] = ((r1gc_sfh0(i15, wb) & r27w) << 4) + r29w;
            Q1[j] = ((r1gc_sfh0(i18, wb) & r27w) << 4) + r29w;
            Q2[j] = ((r1gc_sfh0(i19, wb) & r27w) << 4) + r29w;
            I15[j + 1] = i15; I18[j + 1] = i18; I19[j + 1] = i19;
            V0[j + 1] = r1gc_v(r1nj_ld(ls, Q0[j]));
            V1[j + 1] = r1gc_v(r1nj_ld(ls, Q1[j]));
            V2[j + 1] = r1gc_v(r1nj_ld(ls, Q2[j]));
        }
        (void)A1; (void)A2;
        /* cull flag of triangle j (vertices V*[j]), 4 per helper call */
        for (uint32_t j = 0; j < nb; j += 4) {
            u128 x0, y0, x1, y1, x2, y2;
            for (int l = 0; l < 4; l++) {
                const uint32_t t = j + (uint32_t)l <= nb ? j + (uint32_t)l : nb;
                x0._u32[l] = (uint32_t)_mm_cvtsi128_si32(V0[t]);
                y0._u32[l] = (uint32_t)_mm_extract_epi32(V0[t], 1);
                x1._u32[l] = (uint32_t)_mm_cvtsi128_si32(V1[t]);
                y1._u32[l] = (uint32_t)_mm_extract_epi32(V1[t], 1);
                x2._u32[l] = (uint32_t)_mm_cvtsi128_si32(V2[t]);
                y2._u32[l] = (uint32_t)_mm_extract_epi32(V2[t], 1);
            }
            const u128 d1x = spu_fs(x1, x0), d1y = spu_fs(y1, y0);
            const u128 d2x = spu_fs(x2, x0), d2y = spu_fs(y2, y0);
            const u128 z = spu_fnms(d1y, d2x, spu_fm(d1x, d2y));
            const u128 c = spu_fcgt(spu_fm(z, s31), s35);
            for (int l = 0; l < 4; l++) keep[j + (uint32_t)l] = c._u32[l];
        }
        /* commit in order */
        uint32_t lo = 0xFFFFFFFFu, hi = 0, j = 0;
        for (; j < nb; j++) {
            const uint32_t p9 = (uint32_t)_mm_cvtsi128_si32(r9);
            const uint32_t p0 = p9 & SPU_LS_MASK & ~1u;
            const uint32_t p1 = (p9 + r22w) & SPU_LS_MASK & ~1u;
            const uint32_t p2 = (p9 + r21w) & SPU_LS_MASK & ~1u;
            uint32_t l2 = lo, h2 = hi;
            if (p0 < l2) l2 = p0;
            if (p1 < l2) l2 = p1;
            if (p2 < l2) l2 = p2;
            if (p0 + 2u > h2) h2 = p0 + 2u;
            if (p1 + 2u > h2) h2 = p1 + 2u;
            if (p2 + 2u > h2) h2 = p2 + 2u;
            const uint32_t a = A0[j];
            if (r1gc_hit_w0rot(a, a, hw0, l2, h2) || r1gc_hit_w0rot(a + r22w, a + r22w, hw0, l2, h2) ||
                r1gc_hit_w0rot(a + r21w, a + r21w, hw0, l2, h2) || r1gc_hit_w0rot(bq, r32w, hw0, l2, h2) ||
                r1gc_hit_q(Q0[j], l2, h2) || r1gc_hit_q(Q1[j], l2, h2) || r1gc_hit_q(Q2[j], l2, h2))
                break;
            lo = l2; hi = h2;
            ls[p0] = (uint8_t)(I15[j] >> 8); ls[p0 + 1] = (uint8_t)I15[j];
            ls[p1] = (uint8_t)(I18[j] >> 8); ls[p1 + 1] = (uint8_t)I18[j];
            ls[p2] = (uint8_t)(I19[j] >> 8); ls[p2 + 1] = (uint8_t)I19[j];
            const __m128i and3 = _mm_and_si128(_mm_and_si128(V0[j], V1[j]), V2[j]);
            const __m128i m = _mm_and_si128(_mm_or_si128(_mm_set1_epi32((int)keep[j]), r30),
                                            _mm_cmpeq_epi32(and3, r33));
            const __m128i rot = _mm_shuffle_epi32(m, _MM_SHUFFLE(2, 1, 0, 3));
            const __m128i adv = _mm_andnot_si128(_mm_cmpeq_epi32(rot, _mm_setzero_si128()), _mm_set1_epi32(6));
            r9 = _mm_add_epi32(r9, adv);
        }
        done += j;
        r11 += 6u * j;
        left -= j;
        if (j) { v0 = V0[j]; v1 = V1[j]; v2 = V2[j]; w15 = I15[j]; w18 = I18[j]; w19 = I19[j]; }
        if (j < nb) { R1GC_COUNT(g_r1gc_42C8_stops, 1); break; }
    }
    if (!done) { R1NJ_STAT(b42_decl[3], 1); return; }
    R1GC_COUNT(g_r1gc_42C8_iters, done);
    R1NJ_STAT(b42_iters, done);
    /* r15/r18/r19 as the last done iteration loaded them; nothing has been
     * stored since that read, so the local store still holds its quadwords */
    const uint32_t a = r11 - 6u;
    u128 ra; ra._u32[0] = a + 14u;
    ctx->gpr[15] = spu_rotqby(r1nj_ld(ls, a), ra);
    ra._u32[0] = a + r22w + 14u;
    ctx->gpr[18] = spu_rotqby(r1nj_ld(ls, a + r22w), ra);
    ra._u32[0] = a + r21w + 14u;
    ctx->gpr[19] = spu_rotqby(r1nj_ld(ls, a + r21w), ra);
    ctx->gpr[4] = r1gc_u(v0); ctx->gpr[13] = r1gc_u(v1); ctx->gpr[14] = r1gc_u(v2);
    ctx->gpr[9] = r1gc_u(r9);
    const __m128i d = _mm_set1_epi32((int)(6u * done));
    ctx->gpr[11] = r1gc_u(_mm_add_epi32(r1gc_v(g[11]), d));
    (void)w15; (void)w18; (void)w19;
}
#endif
