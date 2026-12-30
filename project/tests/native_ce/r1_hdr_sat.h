/* V10: OLD RFOM_HDR_SAT (rsx_d3d12_backend.c 3889-3900, shader 2384-2385) for CE's HDR present pass.
 * RFOM_HDR_SAT, else PORT_HDR_SAT: a number (decimal comma accepted, >= 0), else 1; clamped 0..2.
 * OLD scales the chroma in BT.2020 linear light around its luminance and clips below 0:
 *   n = max(y + (n - y) * sat, 0), y = dot(n, (0.2627, 0.6780, 0.0593)).
 * CE's present pass works in BT.709 (scRGB) linear light, so the block converts to BT.2020 and back
 * with OLD's matrices, at the same point (after the paper white, before the peak roll-off). sat = 1
 * (the default) skips it: the picture is exactly CE's. hdr2.z carries the amount. */
#ifndef R1_HDR_SAT_H
#define R1_HDR_SAT_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* OLD hdr_env: RFOM_<name>, else PORT_<name> (empty = unset, handled in parse) */
static const char* r1_hs_env(const char* rfom, const char* port)
{
    const char* e = getenv(rfom);
    return e && *e ? e : getenv(port);
}

/* OLD hdr_envf + its clamp; *bad = the value was set but not a number */
static float r1_hdr_sat_parse(const char* e, int* bad)
{
    float s = 1.0f;
    *bad = 0;
    if (e && *e) {
        char b[32]; size_t i = 0;
        for (; e[i] && i < sizeof b - 1; i++) b[i] = e[i] == ',' ? '.' : e[i];
        b[i] = 0;
        char* end = NULL;
        const double v = strtod(b, &end);
        if (end != b && v >= 0.0) s = (float)v;
        else *bad = 1;
    }
    if (!(s >= 0.0f)) s = 1.0f;
    if (s > 2.0f) s = 2.0f;
    return s;
}

static float r1_hdr_sat(void)
{
    static int done;
    static float s = 1.0f;
    if (!done) {
        int bad;
        const char* e = r1_hs_env("RFOM_HDR_SAT", "PORT_HDR_SAT");
        s = r1_hdr_sat_parse(e, &bad);
        if (bad) fprintf(stderr, "[display] RFOM_HDR_SAT=%s is not a number -- using 1\n", e);
        else if (s < 0.25f) fprintf(stderr, "[display] HDR saturation %.2f: the picture is (nearly) grey-scale\n", s);
        done = 1;
    }
    return s;
}

#define R1_HDR_SAT_ANCHOR "    float3 o = lin * hdr.x;\n"
static const char kR1HdrSatHLSL[] =
    "    if (hdr.w < 1.5 && hdr2.z != 1.0) {\n"
    "        float3 r1n = float3(dot(o, float3(0.627404, 0.329283, 0.043313)), dot(o, float3(0.069097, 0.919540, 0.011362)),\n"
    "                            dot(o, float3(0.016391, 0.088013, 0.895595)));\n"
    "        const float r1y = dot(r1n, float3(0.2627, 0.6780, 0.0593));\n"
    "        r1n = max(r1y + (r1n - r1y) * hdr2.z, 0.0);\n"
    "        o = float3(dot(r1n, float3(1.660491, -0.587641, -0.072850)), dot(r1n, float3(-0.124550, 1.132900, -0.008349)),\n"
    "                   dot(r1n, float3(-0.018151, -0.100579, 1.118730)));\n"
    "    }\n";

/* the HDR present pass with the saturation block after R1_HDR_SAT_ANCHOR; the source as is when the
 * anchor is missing (test_r1_hdr_sat pins it) */
static const char* r1_hdr_sat_hlsl(const char* src)
{
    static char* out;
    if (out) return out;
    const char* a = strstr(src, R1_HDR_SAT_ANCHOR);
    if (!a) { fprintf(stderr, "[rsx engine/vulkan] HDR saturation: present pass anchor missing; RFOM_HDR_SAT ignored\n"); return src; }
    const size_t pre = (size_t)(a - src) + strlen(R1_HDR_SAT_ANCHOR), ins = strlen(kR1HdrSatHLSL), n = strlen(src);
    out = (char*)malloc(n + ins + 1);
    if (!out) return src;
    memcpy(out, src, pre);
    memcpy(out + pre, kR1HdrSatHLSL, ins);
    memcpy(out + pre + ins, src + pre, n - pre + 1);
    return out;
}
#endif
