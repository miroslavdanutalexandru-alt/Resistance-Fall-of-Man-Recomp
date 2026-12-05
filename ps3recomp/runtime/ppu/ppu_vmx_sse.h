/* ppu_vmx_sse.h -- SSE4.1 (+FMA when the TU has it) versions of the hot VMX
 * helpers of ppu_vmx.h, bit-exact with the scalar ones: same NaN precedence,
 * VSCR[NJ] flushing, SAT bit and CR6 result. Vector registers stay big-endian
 * in memory; each helper byte-swaps its lanes in, works on natural lanes and
 * swaps back (one PSHUFB each way).
 *
 * Included by ppu_vmx.h when the TU is built with SSE4.1 (the lifted code is
 * x86-64-v3 by default, -DPORT_PPU_V3=OFF = SSE4.1) and PPU_VMX_SCALAR is not
 * defined (CMake -DPORT_PPU_VMX_SSE=OFF). ppu_vmx.h then routes the scalar
 * names here. Equivalence test: ps3recomp/runtime/ppu/tests/test_vmx_sse.c.
 *
 * The approach (byte-swap to native lanes, scalar-exact NaN/denormal fix-ups,
 * FMA only where the scalar code calls fmaf) follows the inFamous 2 port's
 * engine/runtime/ppu/ppu_vmx_sse.h:
 *   Copyright (c) 2026 Sami Enazi -- MIT License.
 *   Permission is hereby granted, free of charge, to any person obtaining a copy
 *   of this software and associated documentation files (the "Software"), to deal
 *   in the Software without restriction, including without limitation the rights
 *   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *   copies of the Software, and to permit persons to whom the Software is
 *   furnished to do so, subject to the following conditions:
 *   The above copyright notice and this permission notice shall be included in
 *   all copies or substantial portions of the Software.
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *   SOFTWARE.
 * Semantics here are ours (ppu_vmx.h), which differ from that file in places:
 * float compares do not flush denormals, vmaxfp/vminfp do not flush inputs.
 */
#ifndef PPU_VMX_SSE_H
#define PPU_VMX_SSE_H

#include <immintrin.h>

#define VSSE static inline

/* ---- lanes ---- */
VSSE __m128i vs_ld(const void* p) { return _mm_loadu_si128((const __m128i*)p); }
VSSE void    vs_st(void* p, __m128i v) { _mm_storeu_si128((__m128i*)p, v); }
VSSE __m128i vs_bs32(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)); }
VSSE __m128i vs_bs16(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14)); }
VSSE __m128i vs_ldw(const void* p) { return vs_bs32(vs_ld(p)); }
VSSE void    vs_stw(void* p, __m128i v) { vs_st(p, vs_bs32(v)); }
VSSE __m128i vs_ldh(const void* p) { return vs_bs16(vs_ld(p)); }
VSSE void    vs_sth(void* p, __m128i v) { vs_st(p, vs_bs16(v)); }
VSSE __m128  vs_f(__m128i v) { return _mm_castsi128_ps(v); }
VSSE __m128i vs_i(__m128 v) { return _mm_castps_si128(v); }
VSSE int     vs_any(__m128i m) { return !_mm_testz_si128(m, m); }

/* ---- float fix-ups (ppu_vmx.h vmx_flush / vmx_fix / vmx_vnan2 / vmx_vnan1) ---- */
VSSE __m128i vs_flush(__m128i x, uint32_t vscr) {
    if (!(vscr & VMX_NJ)) return x;
    const __m128i z = _mm_cmpeq_epi32(_mm_and_si128(x, _mm_set1_epi32(0x7F800000)), _mm_setzero_si128());
    return _mm_blendv_epi8(x, _mm_and_si128(x, _mm_set1_epi32((int)0x80000000u)), z);
}
VSSE __m128i vs_isnan(__m128i x) {
    return _mm_cmpgt_epi32(_mm_and_si128(x, _mm_set1_epi32(0x7FFFFFFF)), _mm_set1_epi32(0x7F800000));
}
VSSE __m128i vs_fix(__m128i r) { return _mm_blendv_epi8(r, _mm_set1_epi32(0x7FC00000), vs_isnan(r)); }
VSSE __m128i vs_nan1(__m128i r, __m128i b) {
    return _mm_blendv_epi8(vs_fix(r), _mm_or_si128(b, _mm_set1_epi32(0x7FC00000)), vs_isnan(b));
}
VSSE __m128i vs_nan2(__m128i r, __m128i a, __m128i b) {
    return _mm_blendv_epi8(vs_nan1(r, b), _mm_or_si128(a, _mm_set1_epi32(0x7FC00000)), vs_isnan(a));
}

/* ======================================================================
 * floating point
 * ==================================================================== */
VSSE void vmx_sse_vaddfp(void* d, const void* a_, const void* b_, uint32_t vscr) {
    const __m128i x = vs_flush(vs_ldw(a_), vscr), y = vs_flush(vs_ldw(b_), vscr);
    vs_stw(d, vs_flush(vs_nan2(vs_i(_mm_add_ps(vs_f(x), vs_f(y))), x, y), vscr));
}
VSSE void vmx_sse_vsubfp(void* d, const void* a_, const void* b_, uint32_t vscr) {
    const __m128i x = vs_flush(vs_ldw(a_), vscr), y = vs_flush(vs_ldw(b_), vscr);
    vs_stw(d, vs_flush(vs_nan2(vs_i(_mm_sub_ps(vs_f(x), vs_f(y))), x, y), vscr));
}
/* max(-0,+0) = +0 (AND of the bits), min = -0 (OR); equal non-zero lanes have equal bits */
VSSE void vmx_sse_vmaxfp(void* d, const void* a_, const void* b_, uint32_t vscr) {
    const __m128i x = vs_ldw(a_), y = vs_ldw(b_);
    const __m128i eq = vs_i(_mm_cmpeq_ps(vs_f(x), vs_f(y)));
    const __m128i m = _mm_blendv_epi8(vs_i(_mm_max_ps(vs_f(x), vs_f(y))), _mm_and_si128(x, y), eq);
    vs_stw(d, vs_flush(vs_nan2(m, x, y), vscr));
}
VSSE void vmx_sse_vminfp(void* d, const void* a_, const void* b_, uint32_t vscr) {
    const __m128i x = vs_ldw(a_), y = vs_ldw(b_);
    const __m128i eq = vs_i(_mm_cmpeq_ps(vs_f(x), vs_f(y)));
    const __m128i m = _mm_blendv_epi8(vs_i(_mm_min_ps(vs_f(x), vs_f(y))), _mm_or_si128(x, y), eq);
    vs_stw(d, vs_flush(vs_nan2(m, x, y), vscr));
}
#ifdef __FMA__
/* the scalar helpers call fmaf; without hardware FMA they stay scalar */
VSSE void vmx_sse_vmaddfp(void* d, const void* a_, const void* b_, const void* c_, uint32_t vscr) {
    const __m128i x = vs_flush(vs_ldw(a_), vscr), y = vs_flush(vs_ldw(b_), vscr), z = vs_flush(vs_ldw(c_), vscr);
    vs_stw(d, vs_flush(vs_fix(vs_i(_mm_fmadd_ps(vs_f(x), vs_f(z), vs_f(y)))), vscr));
}
/* -fmaf(x, z, -y): negate after rounding (an exact zero comes out -0, as in the scalar code) */
VSSE void vmx_sse_vnmsubfp(void* d, const void* a_, const void* b_, const void* c_, uint32_t vscr) {
    const __m128i x = vs_flush(vs_ldw(a_), vscr), y = vs_flush(vs_ldw(b_), vscr), z = vs_flush(vs_ldw(c_), vscr);
    const __m128 sg = _mm_castsi128_ps(_mm_set1_epi32((int)0x80000000u));
    const __m128 r = _mm_xor_ps(_mm_fmadd_ps(vs_f(x), vs_f(z), _mm_xor_ps(vs_f(y), sg)), sg);
    vs_stw(d, vs_flush(vs_fix(vs_i(r)), vscr));
}
#endif

#define VSSE_FUN(name, flush_in, expr) \
VSSE void name(void* d, const void* b_, uint32_t vscr) { \
    __m128i y = vs_ldw(b_); if (flush_in) y = vs_flush(y, vscr); \
    const __m128 f = vs_f(y); (void)f; \
    vs_stw(d, vs_flush(vs_nan1(vs_i(expr), y), vscr)); }
VSSE_FUN(vmx_sse_vrefp, 1, _mm_div_ps(_mm_set1_ps(1.0f), f))
VSSE_FUN(vmx_sse_vrsqrtefp, 1, _mm_div_ps(_mm_set1_ps(1.0f), _mm_sqrt_ps(f)))
VSSE_FUN(vmx_sse_vrfin, 0, _mm_round_ps(f, _MM_FROUND_CUR_DIRECTION))
VSSE_FUN(vmx_sse_vrfiz, 0, _mm_round_ps(f, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC))
VSSE_FUN(vmx_sse_vrfip, 1, _mm_round_ps(f, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC))
VSSE_FUN(vmx_sse_vrfim, 1, _mm_round_ps(f, _MM_FROUND_TO_NEG_INF | _MM_FROUND_NO_EXC))

/* 2^e for e in [-31, 31]: always a normal float, so the multiply is exact like ldexpf */
VSSE __m128 vs_pow2(int e) { return _mm_castsi128_ps(_mm_set1_epi32((127 + e) << 23)); }

/* (float)u32 = hi16 * 65536 + lo16: both terms exact, one rounding */
VSSE void vmx_sse_vcfux(void* d, const void* b_, unsigned uimm) {
    const __m128i u = vs_ldw(b_);
    const __m128 hi = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srli_epi32(u, 16)), _mm_set1_ps(65536.0f));
    const __m128 f = _mm_add_ps(hi, _mm_cvtepi32_ps(_mm_and_si128(u, _mm_set1_epi32(0xFFFF))));
    vs_stw(d, vs_i(_mm_mul_ps(f, vs_pow2(-(int)(uimm & 31)))));
}
VSSE void vmx_sse_vcfsx(void* d, const void* b_, unsigned uimm) {
    vs_stw(d, vs_i(_mm_mul_ps(_mm_cvtepi32_ps(vs_ldw(b_)), vs_pow2(-(int)(uimm & 31)))));
}
VSSE void vmx_sse_vctsxs(void* d, const void* b_, unsigned uimm, uint32_t* vscr) {
    const __m128 f = _mm_mul_ps(vs_f(vs_ldw(b_)), vs_pow2((int)(uimm & 31)));
    const __m128i hi = vs_i(_mm_cmpge_ps(f, _mm_set1_ps(2147483648.0f)));
    const __m128i lo = vs_i(_mm_cmplt_ps(f, _mm_set1_ps(-2147483648.0f)));
    const __m128i nan = vs_i(_mm_cmpunord_ps(f, f));
    __m128i v = _mm_cvttps_epi32(f);                       /* 0x80000000 when out of range */
    v = _mm_blendv_epi8(v, _mm_set1_epi32(0x7FFFFFFF), hi);
    v = _mm_andnot_si128(nan, v);
    if (vs_any(_mm_or_si128(hi, lo))) *vscr |= VMX_SAT;
    vs_stw(d, v);
}
VSSE void vmx_sse_vctuxs(void* d, const void* b_, unsigned uimm, uint32_t* vscr) {
    const __m128 f = _mm_mul_ps(vs_f(vs_ldw(b_)), vs_pow2((int)(uimm & 31)));
    const __m128 two31 = _mm_set1_ps(2147483648.0f);
    const __m128i neg = vs_i(_mm_cmplt_ps(f, _mm_setzero_ps()));
    const __m128i big = vs_i(_mm_cmpge_ps(f, _mm_set1_ps(4294967296.0f)));
    const __m128i hi = vs_i(_mm_cmpge_ps(f, two31));
    const __m128i nan = vs_i(_mm_cmpunord_ps(f, f));
    const __m128i tlo = _mm_cvttps_epi32(f);
    const __m128i thi = _mm_xor_si128(_mm_cvttps_epi32(_mm_sub_ps(f, two31)), _mm_set1_epi32((int)0x80000000u));
    __m128i v = _mm_blendv_epi8(tlo, thi, hi);
    v = _mm_or_si128(v, big);
    v = _mm_andnot_si128(_mm_or_si128(neg, nan), v);
    if (vs_any(_mm_or_si128(neg, big))) *vscr |= VMX_SAT;
    vs_stw(d, v);
}

/* ---- compares; record forms return the CR6 nibble [all, 0, none, 0] ---- */
VSSE uint32_t vs_cr6_ps(__m128 m) { const int k = _mm_movemask_ps(m); return (uint32_t)((k == 0xF) << 3 | (k == 0) << 1); }
VSSE uint32_t vs_cr6_b(__m128i m) { const int k = _mm_movemask_epi8(m); return (uint32_t)((k == 0xFFFF) << 3 | (k == 0) << 1); }
#define VSSE_FCMP(name, op) \
VSSE uint32_t name(void* d, const void* a_, const void* b_) { \
    const __m128 m = op(vs_f(vs_ldw(a_)), vs_f(vs_ldw(b_))); vs_st(d, vs_i(m)); return vs_cr6_ps(m); }
VSSE_FCMP(vmx_sse_vcmpeqfp, _mm_cmpeq_ps)
VSSE_FCMP(vmx_sse_vcmpgefp, _mm_cmpge_ps)
VSSE_FCMP(vmx_sse_vcmpgtfp, _mm_cmpgt_ps)

#define VSSE_ICMP(name, ld, op) \
VSSE uint32_t name(void* d, const void* a_, const void* b_) { \
    const __m128i m = op(ld(a_), ld(b_)); vs_st(d, m); return vs_cr6_b(m); }
VSSE __m128i vs_gtub(__m128i a, __m128i b) { const __m128i s = _mm_set1_epi8((char)0x80); return _mm_cmpgt_epi8(_mm_xor_si128(a, s), _mm_xor_si128(b, s)); }
VSSE __m128i vs_gtuh(__m128i a, __m128i b) { const __m128i s = _mm_set1_epi16((short)0x8000); return _mm_cmpgt_epi16(_mm_xor_si128(a, s), _mm_xor_si128(b, s)); }
VSSE __m128i vs_gtuw(__m128i a, __m128i b) { const __m128i s = _mm_set1_epi32((int)0x80000000u); return _mm_cmpgt_epi32(_mm_xor_si128(a, s), _mm_xor_si128(b, s)); }
VSSE_ICMP(vmx_sse_vcmpequb, vs_ld, _mm_cmpeq_epi8)
VSSE_ICMP(vmx_sse_vcmpequh, vs_ld, _mm_cmpeq_epi16)
VSSE_ICMP(vmx_sse_vcmpequw, vs_ld, _mm_cmpeq_epi32)
VSSE_ICMP(vmx_sse_vcmpgtub, vs_ld, vs_gtub)
VSSE_ICMP(vmx_sse_vcmpgtuh, vs_ldh, vs_gtuh)
VSSE_ICMP(vmx_sse_vcmpgtuw, vs_ldw, vs_gtuw)
VSSE_ICMP(vmx_sse_vcmpgtsb, vs_ld, _mm_cmpgt_epi8)
VSSE_ICMP(vmx_sse_vcmpgtsh, vs_ldh, _mm_cmpgt_epi16)
VSSE_ICMP(vmx_sse_vcmpgtsw, vs_ldw, _mm_cmpgt_epi32)

/* ======================================================================
 * integer multiply-add / multiply-sum
 * ==================================================================== */
/* after vs_ldh, 32-bit lane i holds BE halfword 2i in its low half and 2i+1 in its high half */
VSSE void vmx_sse_vmsumshm(void* d, const void* a_, const void* b_, const void* c_) {
    vs_stw(d, _mm_add_epi32(_mm_madd_epi16(vs_ldh(a_), vs_ldh(b_)), vs_ldw(c_)));
}
VSSE void vmx_sse_vmsumuhm(void* d, const void* a_, const void* b_, const void* c_) {
    const __m128i a = vs_ldh(a_), b = vs_ldh(b_), m = _mm_set1_epi32(0xFFFF);
    const __m128i pe = _mm_mullo_epi32(_mm_and_si128(a, m), _mm_and_si128(b, m));
    const __m128i po = _mm_mullo_epi32(_mm_srli_epi32(a, 16), _mm_srli_epi32(b, 16));
    vs_stw(d, _mm_add_epi32(_mm_add_epi32(pe, po), vs_ldw(c_)));
}
VSSE void vmx_sse_vmladduhm(void* d, const void* a_, const void* b_, const void* c_) {
    vs_sth(d, _mm_add_epi16(_mm_mullo_epi16(vs_ldh(a_), vs_ldh(b_)), vs_ldh(c_)));
}
/* the bytes of a word are summed, so their order inside the word does not matter */
VSSE void vmx_sse_vmsumubm(void* d, const void* a_, const void* b_, const void* c_) {
    const __m128i a = vs_ld(a_), b = vs_ld(b_), m = _mm_set1_epi16(0xFF);
    const __m128i se = _mm_madd_epi16(_mm_and_si128(a, m), _mm_and_si128(b, m));
    const __m128i so = _mm_madd_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8));
    vs_stw(d, _mm_add_epi32(_mm_add_epi32(se, so), vs_ldw(c_)));
}
VSSE void vmx_sse_vmsummbm(void* d, const void* a_, const void* b_, const void* c_) {
    const __m128i a = vs_ld(a_), b = vs_ld(b_), m = _mm_set1_epi16(0xFF);
    const __m128i se = _mm_madd_epi16(_mm_srai_epi16(_mm_slli_epi16(a, 8), 8), _mm_and_si128(b, m));
    const __m128i so = _mm_madd_epi16(_mm_srai_epi16(a, 8), _mm_srli_epi16(b, 8));
    vs_stw(d, _mm_add_epi32(_mm_add_epi32(se, so), vs_ldw(c_)));
}
/* (a*b [+0x4000]) >> 15 + c, saturated to int16, in 32-bit lanes (even and odd halves apart) */
VSSE void vs_mhadd(void* d, const void* a_, const void* b_, const void* c_, uint32_t* vscr, int rnd) {
    const __m128i a = vs_ldh(a_), b = vs_ldh(b_), c = vs_ldh(c_), k = _mm_set1_epi32(rnd ? 0x4000 : 0);
    const __m128i ae = _mm_srai_epi32(_mm_slli_epi32(a, 16), 16), ao = _mm_srai_epi32(a, 16);
    const __m128i be = _mm_srai_epi32(_mm_slli_epi32(b, 16), 16), bo = _mm_srai_epi32(b, 16);
    const __m128i ce = _mm_srai_epi32(_mm_slli_epi32(c, 16), 16), co = _mm_srai_epi32(c, 16);
    const __m128i se = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_mullo_epi32(ae, be), k), 15), ce);
    const __m128i so = _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_mullo_epi32(ao, bo), k), 15), co);
    const __m128i lo = _mm_set1_epi32(-32768), hi = _mm_set1_epi32(32767);
    const __m128i qe = _mm_min_epi32(_mm_max_epi32(se, lo), hi), qo = _mm_min_epi32(_mm_max_epi32(so, lo), hi);
    if (vs_any(_mm_or_si128(_mm_xor_si128(qe, se), _mm_xor_si128(qo, so)))) *vscr |= VMX_SAT;
    vs_sth(d, _mm_or_si128(_mm_and_si128(qe, _mm_set1_epi32(0xFFFF)), _mm_slli_epi32(qo, 16)));
}
VSSE void vmx_sse_vmhaddshs(void* d, const void* a_, const void* b_, const void* c_, uint32_t* vscr) { vs_mhadd(d, a_, b_, c_, vscr, 0); }
VSSE void vmx_sse_vmhraddshs(void* d, const void* a_, const void* b_, const void* c_, uint32_t* vscr) { vs_mhadd(d, a_, b_, c_, vscr, 1); }

/* even / odd unsigned byte multiplies: 16-bit lane i = bytes 2i (low, even) and 2i+1 (high, odd) */
VSSE void vmx_sse_vmuleub(void* d, const void* a_, const void* b_) {
    const __m128i m = _mm_set1_epi16(0xFF);
    vs_sth(d, _mm_mullo_epi16(_mm_and_si128(vs_ld(a_), m), _mm_and_si128(vs_ld(b_), m)));
}
VSSE void vmx_sse_vmuloub(void* d, const void* a_, const void* b_) {
    vs_sth(d, _mm_mullo_epi16(_mm_srli_epi16(vs_ld(a_), 8), _mm_srli_epi16(vs_ld(b_), 8)));
}

/* ---- packs: A's elements fill the high (first) half, B's the second ---- */
VSSE void vmx_sse_vpkuhum(void* d, const void* a_, const void* b_, uint32_t* vscr) {
    (void)vscr;
    const __m128i sh = _mm_setr_epi8(1, 3, 5, 7, 9, 11, 13, 15, -1, -1, -1, -1, -1, -1, -1, -1);
    vs_st(d, _mm_unpacklo_epi64(_mm_shuffle_epi8(vs_ld(a_), sh), _mm_shuffle_epi8(vs_ld(b_), sh)));
}
VSSE void vmx_sse_vpkuhus(void* d, const void* a_, const void* b_, uint32_t* vscr) {
    const __m128i a = vs_ldh(a_), b = vs_ldh(b_), m = _mm_set1_epi16(0xFF);
    const __m128i qa = _mm_min_epu16(a, m), qb = _mm_min_epu16(b, m);
    if (vs_any(_mm_or_si128(_mm_xor_si128(qa, a), _mm_xor_si128(qb, b)))) *vscr |= VMX_SAT;
    vs_st(d, _mm_packus_epi16(qa, qb));
}
VSSE void vmx_sse_vpkshus(void* d, const void* a_, const void* b_, uint32_t* vscr) {
    const __m128i a = vs_ldh(a_), b = vs_ldh(b_), z = _mm_setzero_si128(), m = _mm_set1_epi16(0xFF);
    const __m128i qa = _mm_min_epi16(_mm_max_epi16(a, z), m), qb = _mm_min_epi16(_mm_max_epi16(b, z), m);
    if (vs_any(_mm_or_si128(_mm_xor_si128(qa, a), _mm_xor_si128(qb, b)))) *vscr |= VMX_SAT;
    vs_st(d, _mm_packus_epi16(qa, qb));
}
VSSE void vmx_sse_vpkshss(void* d, const void* a_, const void* b_, uint32_t* vscr) {
    const __m128i a = vs_ldh(a_), b = vs_ldh(b_), lo = _mm_set1_epi16(-128), hi = _mm_set1_epi16(127);
    const __m128i qa = _mm_min_epi16(_mm_max_epi16(a, lo), hi), qb = _mm_min_epi16(_mm_max_epi16(b, lo), hi);
    if (vs_any(_mm_or_si128(_mm_xor_si128(qa, a), _mm_xor_si128(qb, b)))) *vscr |= VMX_SAT;
    vs_st(d, _mm_packs_epi16(qa, qb));
}

/* ---- unpack: sign-extend 8 bytes (high half when lo == 0) to halfwords ---- */
VSSE void vmx_sse_vupksb(void* d, const void* b_, int lo) {
    __m128i b = vs_ld(b_);
    if (lo) b = _mm_srli_si128(b, 8);
    vs_sth(d, _mm_cvtepi8_epi16(b));
}

#endif /* PPU_VMX_SSE_H */
