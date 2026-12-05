/* test_vmx_sse.c -- ppu_vmx_sse.h must be bit-identical to the scalar helpers
 * of ppu_vmx.h: result vector, VSCR SAT bit and CR6 nibble, for random and
 * special inputs (NaN, sNaN, +-inf, +-0, denormals, saturation edges), with
 * VSCR[NJ] on and off and all four host rounding modes.
 *
 *   clang -O2 -march=x86-64-v3 -ffp-contract=off -I.. test_vmx_sse.c -o t.exe && t.exe
 *   clang -O2 -msse4.1         -ffp-contract=off -I.. test_vmx_sse.c -o t.exe && t.exe
 */
#define PPU_VMX_SSE_NO_REDIRECT
#include "ppu_vmx.h"
#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>

#if !defined(__SSE4_1__)
#error build with -msse4.1 or -march=x86-64-v3
#endif

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd32(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 16); }

static const uint32_t k_fspecial[] = {
    0x00000000u, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFFA00005u,
    0x00000001u, 0x807FFFFFu, 0x00400000u, 0x3F800000u, 0xBF800000u, 0x3F000000u, 0xBF000000u, 0x3FC00000u,
    0x4F000000u, 0xCF000000u, 0x4F800000u, 0x4F7FFFFFu, 0xCF000001u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x00800000u,
    0x3EFFFFFFu, 0x40200000u, 0xC0200000u, 0x4B000001u, 0x34000000u,
};
static const uint32_t k_ispecial[] = {
    0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0x00FF00FF, 0x80008000u,
    0x7FFF8000u, 0x01000100u, 0x80808080u, 0x7F7F7F7Fu,
};
#define NFS (sizeof k_fspecial / sizeof k_fspecial[0])
#define NIS (sizeof k_ispecial / sizeof k_ispecial[0])

/* a vector: mode 0 random bits, 1 float-special lanes, 2 int-special lanes, 3 small floats, 4 mixed */
static void gen(uint8_t* v, int mode) {
    for (int i = 0; i < 4; i++) {
        uint32_t w;
        int m = mode == 4 ? (int)(rnd32() % 4) : mode;
        if (m == 0) w = rnd32();
        else if (m == 1) w = k_fspecial[rnd32() % NFS];
        else if (m == 2) w = k_ispecial[rnd32() % NIS] ^ ((rnd32() & 7) == 0 ? rnd32() & 0x00010001u : 0);
        else { float f = (float)((int32_t)(rnd32() % 2000001u) - 1000000) / (float)(1u << (rnd32() % 24)); memcpy(&w, &f, 4); }
        vmx_sw(v, i, w);
    }
}

static long s_fail, s_checks;
static void report(const char* op, const uint8_t* a, const uint8_t* b, const uint8_t* c, const uint8_t* r0, const uint8_t* r1,
                   uint32_t s0, uint32_t s1, uint32_t x0, uint32_t x1, uint32_t vscr, int rm) {
    if (++s_fail > 40) return;
    printf("MISMATCH %s vscr=%08X rm=%d\n  a=", op, vscr, rm);
    for (int i = 0; i < 4; i++) printf("%08X ", vmx_w(a, i));
    printf(" b="); for (int i = 0; i < 4; i++) printf("%08X ", vmx_w(b, i));
    printf(" c="); for (int i = 0; i < 4; i++) printf("%08X ", vmx_w(c, i));
    printf("\n  scalar="); for (int i = 0; i < 4; i++) printf("%08X ", vmx_w(r0, i));
    printf(" sat=%X cr6=%X\n  sse   =", s0, x0); for (int i = 0; i < 4; i++) printf("%08X ", vmx_w(r1, i));
    printf(" sat=%X cr6=%X\n", s1, x1);
}

#define CHECK_(name) do { s_checks++; \
    if (memcmp(r0, r1, 16) || s0 != s1 || x0 != x1) report(name, a, b, c, r0, r1, s0, s1, x0, x1, vscr, rm); } while (0)
#define PRE uint8_t r0[16], r1[16]; uint32_t s0 = vscr, s1 = vscr, x0 = 0, x1 = 0; (void)x0; (void)x1; (void)s0; (void)s1
/* forms (ppu_lifter.py _vmx_helper) */
#define T_AB(op)    { PRE; vmx_##op(r0, a, b); vmx_sse_##op(r1, a, b); CHECK_(#op); }
#define T_ABF(op)   { PRE; vmx_##op(r0, a, b, vscr); vmx_sse_##op(r1, a, b, vscr); CHECK_(#op); }
#define T_ABS(op)   { PRE; vmx_##op(r0, a, b, &s0); vmx_sse_##op(r1, a, b, &s1); CHECK_(#op); }
#define T_ABC(op)   { PRE; vmx_##op(r0, a, b, c); vmx_sse_##op(r1, a, b, c); CHECK_(#op); }
#define T_ABCF(op)  { PRE; vmx_##op(r0, a, b, c, vscr); vmx_sse_##op(r1, a, b, c, vscr); CHECK_(#op); }
#define T_ABCS(op)  { PRE; vmx_##op(r0, a, b, c, &s0); vmx_sse_##op(r1, a, b, c, &s1); CHECK_(#op); }
#define T_BF(op)    { PRE; vmx_##op(r0, b, vscr); vmx_sse_##op(r1, b, vscr); CHECK_(#op); }
#define T_U(op)     { PRE; vmx_##op(r0, b, u); vmx_sse_##op(r1, b, u); CHECK_(#op); }
#define T_US(op)    { PRE; vmx_##op(r0, b, u, &s0); vmx_sse_##op(r1, b, u, &s1); CHECK_(#op); }
#define T_UP(op)    { PRE; vmx_##op(r0, b, lo); vmx_sse_##op(r1, b, lo); CHECK_(#op); }
#define T_CMP(op)   { PRE; x0 = vmx_##op(r0, a, b); x1 = vmx_sse_##op(r1, a, b); CHECK_(#op); }

static void run_one(const uint8_t* a, const uint8_t* b, const uint8_t* c, uint32_t vscr, unsigned u, int lo, int rm) {
    T_ABF(vaddfp) T_ABF(vsubfp) T_ABF(vmaxfp) T_ABF(vminfp)
#ifdef __FMA__
    T_ABCF(vmaddfp) T_ABCF(vnmsubfp)
#endif
    T_BF(vrefp) T_BF(vrsqrtefp) T_BF(vrfin) T_BF(vrfiz) T_BF(vrfip) T_BF(vrfim)
    T_U(vcfux) T_U(vcfsx) T_US(vctsxs) T_US(vctuxs)
    T_CMP(vcmpeqfp) T_CMP(vcmpgefp) T_CMP(vcmpgtfp)
    T_CMP(vcmpequb) T_CMP(vcmpequh) T_CMP(vcmpequw) T_CMP(vcmpgtub) T_CMP(vcmpgtuh) T_CMP(vcmpgtuw)
    T_CMP(vcmpgtsb) T_CMP(vcmpgtsh) T_CMP(vcmpgtsw)
    T_ABC(vmsumshm) T_ABC(vmsumuhm) T_ABC(vmladduhm) T_ABC(vmsumubm) T_ABC(vmsummbm)
    T_ABCS(vmhaddshs) T_ABCS(vmhraddshs)
    T_AB(vmuleub) T_AB(vmuloub)
    T_ABS(vpkuhum) T_ABS(vpkuhus) T_ABS(vpkshus) T_ABS(vpkshss)
    T_UP(vupksb)
}

int main(int argc, char** argv) {
    long iters = argc > 1 ? atol(argv[1]) : 400000;
    static const int k_rm[4] = { FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO };
    uint8_t a[16], b[16], c[16];
    for (int rm = 0; rm < 4; rm++) {
        fesetround(k_rm[rm]);
        for (long it = 0; it < iters; it++) {
            const int mode = (int)(it % 5);
            gen(a, mode); gen(b, (int)(rnd32() % 5)); gen(c, (int)(rnd32() % 5));
            if ((it & 15) == 0) memcpy(b, a, 16);            /* equal lanes: max/min of +-0, compares */
            if ((it & 31) == 1) for (int i = 0; i < 4; i++) vmx_sw(b, i, vmx_w(a, i) ^ 0x80000000u);
            const uint32_t vscr = ((it >> 1) & 1 ? VMX_NJ : 0) | ((it >> 2) & 1 ? VMX_SAT : 0);
            run_one(a, b, c, vscr, (unsigned)(rnd32() % 32), (int)(it & 1), rm);
        }
    }
    fesetround(FE_TONEAREST);
    printf("%ld checks, %ld mismatches (%s)\n", s_checks, s_fail,
#ifdef __FMA__
           "SSE4.1+FMA"
#else
           "SSE4.1, vmaddfp/vnmsubfp stay scalar"
#endif
           );
    return s_fail ? 1 : 0;
}
