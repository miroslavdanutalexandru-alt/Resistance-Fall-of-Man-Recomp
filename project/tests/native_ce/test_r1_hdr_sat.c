/* V10: OLD RFOM_HDR_SAT on CE's HDR present pass (r1_hdr_sat.h).
 * argv[1] = OLD rsx_d3d12_backend.c, argv[2] = generated rsx_vulkan_encode.inc. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_present_passes.h"
#include "r1_hdr_sat.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)

static char* slurp(const char* p)
{
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) {
        size_t k = 0;
        for (long i = 0; i < n; i++) if (b[i] != '\r') b[k++] = b[i];
        b[k] = 0;
    }
    fclose(f);
    return b;
}

/* OLD hdr_envf (verbatim) and the s_hdr_sat lines after it */
static float old_envf(const char* e)
{
    if (!e) return -1.0f;
    char b[32]; size_t i = 0;
    for (; e[i] && i < sizeof b - 1; i++) b[i] = e[i] == ',' ? '.' : e[i];
    b[i] = 0;
    char* end = NULL; const double v = strtod(b, &end);
    return (end != b && v >= 0.0) ? (float)v : -1.0f;
}
static float old_sat(const char* e)
{
    float s = 1.0f;
    { float v = old_envf(e); if (v >= 0) s = v; }
    if (!(s >= 0)) s = 1; if (s > 2) s = 2;
    return s;
}

static const double M[3][3] = { {0.627404, 0.329283, 0.043313}, {0.069097, 0.919540, 0.011362}, {0.016391, 0.088013, 0.895595} };
static const double Mi[3][3] = { {1.660491, -0.587641, -0.072850}, {-0.124550, 1.132900, -0.008349}, {-0.018151, -0.100579, 1.118730} };
static void mul(const double m[3][3], const double v[3], double o[3])
{
    for (int r = 0; r < 3; r++) o[r] = m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2];
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: rsx_d3d12_backend.c(OLD) rsx_vulkan_encode.inc\n"); return 2; }

    /* 1. parse = OLD */
    static const char* vals[] = { "1", "0", "0.5", "0,5", "2", "2.5", "100", "-1", "-0", "abc", "", " 1", "1.5x",
                                  "nan", "inf", "1e0", "0,25", "0.249", "1,999", ".", ",", "+1.2", "0x1" };
    for (unsigned i = 0; i < sizeof vals / sizeof vals[0]; i++) {
        int bad;
        const char* e = *vals[i] ? vals[i] : NULL;   /* OLD hdr_env: empty = unset */
        const float a = r1_hdr_sat_parse(e, &bad), b = old_sat(e);
        CHECK(a == b, "parse '%s' CE %g OLD %g", vals[i], a, b);
        CHECK(bad == (e && old_envf(e) < 0), "warning for '%s'", vals[i]);
    }
    { int bad; CHECK(r1_hdr_sat_parse(NULL, &bad) == 1.0f && !bad, "unset"); }
    { int bad; CHECK(r1_hdr_sat_parse("", &bad) == 1.0f && !bad, "empty = unset"); }

    /* 2. RFOM_ over PORT_, empty = unset */
    _putenv_s("RFOM_HDR_SAT", ""); _putenv_s("PORT_HDR_SAT", "");
    CHECK(r1_hs_env("RFOM_HDR_SAT", "PORT_HDR_SAT") == NULL, "both unset");
    _putenv_s("PORT_HDR_SAT", "0.7");
    CHECK(r1_hs_env("RFOM_HDR_SAT", "PORT_HDR_SAT") && !strcmp(r1_hs_env("RFOM_HDR_SAT", "PORT_HDR_SAT"), "0.7"), "PORT_");
    _putenv_s("RFOM_HDR_SAT", "1.3");
    CHECK(r1_hs_env("RFOM_HDR_SAT", "PORT_HDR_SAT") && !strcmp(r1_hs_env("RFOM_HDR_SAT", "PORT_HDR_SAT"), "1.3"), "RFOM_ first");
    CHECK(fabsf(r1_hdr_sat() - 1.3f) < 1e-6f, "r1_hdr_sat reads RFOM_HDR_SAT");

    /* 3. the block's math (709 -> 2020, OLD sat, back) == OLD's n in BT.2020 */
    double worst = 0;
    static const double sats[] = { 0.0, 0.25, 0.5, 1.5, 2.0 };
    unsigned seed = 12345;
    for (int t = 0; t < 20000; t++) {
        double o[3];
        for (int c = 0; c < 3; c++) { seed = seed * 1103515245u + 12345u; o[c] = (double)((seed >> 8) & 0xFFFF) / 65535.0 * 12.0; }
        for (unsigned s = 0; s < sizeof sats / sizeof sats[0]; s++) {
            const double k = sats[s];
            double n[3], ce[3], ce2020[3];
            mul(M, o, n);
            const double y = n[0] * 0.2627 + n[1] * 0.6780 + n[2] * 0.0593;
            double old[3];
            for (int c = 0; c < 3; c++) old[c] = fmax(y + (n[c] - y) * k, 0.0);
            mul(Mi, old, ce);          /* CE: back to 709 for the rest of its pass */
            mul(M, ce, ce2020);        /* and as 2020 again (HDR10 out / the comparison) */
            for (int c = 0; c < 3; c++) {
                const double d = fabs(ce2020[c] - old[c]) / (1.0 + fabs(old[c]));
                if (d > worst) worst = d;
            }
        }
    }
    CHECK(worst < 2e-5, "709 round trip vs OLD 2020 worst %g", worst);

    /* 4. OLD's literals: matrices and BT.2020 luma in OLD's shader and in the block */
    char* old = slurp(argv[1]);
    CHECK(old != NULL, "cannot read %s", argv[1]);
    if (old) {
        const char* hs = strstr(old, "static const char s_blit_hdr_hlsl[]");
        CHECK(hs != NULL, "OLD HDR shader");
        static const char* lits[] = { "0.627404, 0.329283, 0.043313", "0.069097, 0.919540, 0.011362",
                                      "0.016391, 0.088013, 0.895595", "0.2627, 0.6780, 0.0593",
                                      "1.660491, -0.587641, -0.072850", "-0.124550, 1.132900, -0.008349",
                                      "-0.018151, -0.100579, 1.118730" };
        for (unsigned i = 0; i < sizeof lits / sizeof lits[0]; i++) {
            CHECK(hs && strstr(hs, lits[i]), "OLD literal %s", lits[i]);
            CHECK(strstr(kR1HdrSatHLSL, lits[i]), "block literal %s", lits[i]);
        }
        CHECK(hs && strstr(hs, "n = max(y2 + (n - y2) * k.w, 0.0) * k2.z;"), "OLD sat line");
        CHECK(strstr(kR1HdrSatHLSL, "r1n = max(r1y + (r1n - r1y) * hdr2.z, 0.0);"), "block sat line");
        free(old);
    }

    /* 5. the shader: block once, right after the paper white, before the roll-off; nothing else changed */
    const char* sh = r1_hdr_sat_hlsl(kPresentHdrHLSL);
    const char* a = strstr(sh, R1_HDR_SAT_ANCHOR);
    const char* blk = strstr(sh, kR1HdrSatHLSL);
    const char* roll = strstr(sh, "    if (hdr.w < 1.5) {\n        const float m = max(max(o.r, o.g), o.b);");
    CHECK(sh != kPresentHdrHLSL && a && blk == a + strlen(R1_HDR_SAT_ANCHOR) && roll && blk < roll, "block placement");
    CHECK(blk && !strstr(blk + 1, kR1HdrSatHLSL), "block twice");
    CHECK(strlen(sh) == strlen(kPresentHdrHLSL) + strlen(kR1HdrSatHLSL), "length");
    if (blk) {
        const size_t pre = (size_t)(blk - sh);
        CHECK(!strncmp(sh, kPresentHdrHLSL, pre) && !strcmp(blk + strlen(kR1HdrSatHLSL), kPresentHdrHLSL + pre), "rest unchanged");
    }
    CHECK(!strstr(kPresentHdrHLSL, "hdr2.z"), "hdr2.z already used by CE");
    CHECK(r1_hdr_sat_hlsl(kPresentHdrHLSL) == sh, "cached");

    /* 6. hook pins in the generated encode.inc */
    char* en = slurp(argv[2]);
    CHECK(en != NULL, "cannot read %s", argv[2]);
    if (en) {
        const char* inc = strstr(en, "r1_hdr_sat.h\"\n");
        const char* src = strstr(en, "        const char* r1_hsrc = r1_hdr_sat_hlsl(kPresentHdrHLSL);");
        const char* n = src ? strstr(src, "size_t n = strlen(r1_hsrc);") : NULL;
        const char* cp = n ? strstr(n, "memcpy(t, r1_hsrc, n + 1);") : NULL;
        const char* mod = cp ? strstr(cp, "s_present_hdr_ps = eng_module(t,") : NULL;
        CHECK(inc && src && inc < src && n && cp && mod, "shader hook");
        CHECK(!strstr(en, "strlen(kPresentHdrHLSL)") && !strstr(en, "memcpy(t, kPresentHdrHLSL"), "old shader copy left");
        CHECK(strstr(en, "s_hdr_pq ? 1.0f : 0.0f, s_hdr_hue, r1_hdr_sat(), 0.0f };") != NULL, "constant hook");
        CHECK(!strstr(en, "s_hdr_hue, 0.0f, 0.0f };"), "old constants left");
        free(en);
    }

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("v10 hdr saturation: OLD parse, OLD BT.2020 math (worst %.2g), hooks pinned\n", worst);
    return 0;
}
