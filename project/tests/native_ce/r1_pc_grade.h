/* V7: OLD PS3_DISPLAY_GAMMA (rsx_d3d12_backend.c pc_set_gamma 941-950, blit_init 2495-2498, s_blit_hlsl
 * 2342, present constants 3295) for the CE Vulkan present.
 *
 * OLD: out = in^g on the SDR present pass after sharpen / LUT, g from PS3_DISPLAY_GAMMA at start-up and
 * live from F9 > Brightness (pc_set_gamma). Not > 0 or 0.999..1.001 = off (the pass exactly as before),
 * else clamped to 0.5..2.0. In HDR the slot carries saturation instead: no gamma.
 *
 * CE: a present pass (kR1GradeHLSL, Load 1:1) after FXAA and the area pass, before the blit, only
 * while g > 0 and the HDR pass is not used. RFOM_GAMMA_PASS=0 turns the pass off. */
#ifndef R1_PC_GRADE_H
#define R1_PC_GRADE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

volatile float g_pc_gamma = 0.0f;
void pc_set_gamma(float g)
{
    if (!(g > 0.0f) || (g > 0.999f && g < 1.001f)) g = 0.0f;
    else if (g < 0.5f) g = 0.5f;
    else if (g > 2.0f) g = 2.0f;
    g_pc_gamma = g;
}

/* RFOM_GAMMA_PASS: unset / anything but "0" = on. */
static int r1_gamma_pass_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_GAMMA_PASS"); on = !(e && !strcmp(e, "0")); }
    return on;
}

/* OLD blit_init: PS3_DISPLAY_GAMMA once at start-up, with its log line. */
static void r1_gamma_init(void)
{
    const char* e = getenv("PS3_DISPLAY_GAMMA");
    if (e && *e) {
        pc_set_gamma((float)atof(e));
        fprintf(stderr, "[RSX vulkan] display gamma (PS3_DISPLAY_GAMMA=%s): %s%.2f\n", e,
                g_pc_gamma > 0.0f ? "out = in^" : "off, ", g_pc_gamma > 0.0f ? (double)g_pc_gamma : 1.0);
    }
}

/* The gamma this present applies: 0 = no pass (off, HDR, or RFOM_GAMMA_PASS=0). */
static float r1_gamma_for_present(int hdr_pass)
{
    const float g = g_pc_gamma;
    return r1_gamma_pass_on() && !hdr_pass && g > 0.0f ? g : 0.0f;
}

/* V8: OLD colour-blind filter (rsx_d3d12_backend.c g_pc_cvd_mode 939, cvd() 2324-2334, s_blit_hlsl 2343
 * / s_blit_hdr_hlsl 2396, constants 3296). F9 > Colour-blind filter sets the mode live (rfom_pcextra
 * live_cvd): 0 off, 1 protan, 2 deutan, 3 tritan. OLD applies it after gamma on the SDR pass, and on the
 * SDR source before the HDR encode in HDR. CE: the same pass, a pipeline per mode (R1_CVD; constant-free,
 * so it can run before the HDR pass, whose constants share the frame slot's block). RFOM_CVD_PASS=0 = off. */
volatile int g_pc_cvd_mode = 0;

static int r1_cvd_pass_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_CVD_PASS"); on = !(e && !strcmp(e, "0")); }
    return on;
}

/* OLD's float test on (float)g_pc_cvd_mode: > 0.5 applies; < 1.5 protan, < 2.5 deutan, else tritan. */
static int r1_cvd_for_present(void)
{
    const int m = g_pc_cvd_mode;
    if (!r1_cvd_pass_on() || m < 1) return 0;
    return m > 3 ? 3 : m;
}

/* V9: OLD RFOM_LUT colour grading (rsx_d3d12_backend.c lut_parse / lut_init 2412-2478, PC_LUT grade() 2304-2313,
 * applied by both present shaders before gamma / the colour-blind filter / HDR). Remaster, off by default as
 * in OLD: RFOM_LUT=<name> loads luts\<name>.cube (cwd-relative), RFOM_LUT_MIX=0..100 blends. The 16^3 table
 * (index z*256 + y*16 + x, the mix baked in) is OLD's to the float; CE holds it in a 256x16 RGBA32F texture
 * at t1 (texel (y*16 + x, z) = index z*256 + y*16 + x), read with OLD's own trilinear. */
static int r1_lut_parse(const char* path, float* out /* 4096*4 */)
{
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char ln[256]; int n = 0, got = 0, cap = 0; float* src = NULL;
    while (fgets(ln, sizeof ln, f)) {
        const char* p = ln; while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || *p == '\n' || *p == '\r') continue;
        if (!strncmp(p, "LUT_3D_SIZE", 11)) { n = atoi(p + 11); if (n < 2 || n > 64) break;
                                              cap = n * n * n; src = (float*)malloc(sizeof(float) * 3 * (size_t)cap); continue; }
        if ((*p >= 'A' && *p <= 'Z')) continue;   /* TITLE, DOMAIN_MIN/MAX, LUT_1D_SIZE (1D not supported: n stays 0) */
        if (!src) continue;
        float r, g, b;
        if (sscanf(p, "%f %f %f", &r, &g, &b) == 3 && got < cap) { src[3 * got] = r; src[3 * got + 1] = g; src[3 * got + 2] = b; got++; }
    }
    fclose(f);
    if (!src || got != cap) { free(src); return 0; }
    for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        const float q[3] = { x / 15.0f * (n - 1), y / 15.0f * (n - 1), z / 15.0f * (n - 1) };
        int i0[3], i1[3]; float t[3];
        for (int a = 0; a < 3; a++) { i0[a] = (int)q[a]; if (i0[a] > n - 2) i0[a] = n - 2; i1[a] = i0[a] + 1; t[a] = q[a] - (float)i0[a]; }
        float* o = out + 4 * (z * 256 + y * 16 + x);
        for (int ch = 0; ch < 3; ch++) {
            float v = 0.0f;
            for (int k = 0; k < 8; k++) {   /* .cube order: red fastest, then green, then blue */
                const int xi = (k & 1) ? i1[0] : i0[0], yi = (k & 2) ? i1[1] : i0[1], zi = (k & 4) ? i1[2] : i0[2];
                const float w = ((k & 1) ? t[0] : 1 - t[0]) * ((k & 2) ? t[1] : 1 - t[1]) * ((k & 4) ? t[2] : 1 - t[2]);
                v += w * src[3 * ((zi * n + yi) * n + xi) + ch];
            }
            o[ch] = v;
        }
        o[3] = 1.0f;
    }
    free(src);
    return 1;
}

/* OLD lut_init's CPU half: 1 = tab holds the table to upload, 0 = no LUT (off, or the file is unusable). */
static int r1_lut_load(float* tab /* 4096*4 */)
{
    const char* e = getenv("RFOM_LUT");
    if (!e || !*e || !strcmp(e, "0") || !_stricmp(e, "off")) return 0;
    char path[260]; snprintf(path, sizeof path, "luts\\%s%s", e, strchr(e, '.') ? "" : ".cube");
    if (!r1_lut_parse(path, tab)) { fprintf(stderr, "[display] colour LUT %s: not found or not a 3D .cube LUT; off%c", path, 10); return 0; }
    float mix = 1.0f;
    { const char* m = getenv("RFOM_LUT_MIX"); if (m && *m) { mix = (float)atof(m) / 100.0f; if (mix < 0) mix = 0; if (mix > 1) mix = 1; } }
    for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        float* o = tab + 4 * (z * 256 + y * 16 + x);
        o[0] = x / 15.0f + (o[0] - x / 15.0f) * mix; o[1] = y / 15.0f + (o[1] - y / 15.0f) * mix; o[2] = z / 15.0f + (o[2] - z / 15.0f) * mix;
    }
    fprintf(stderr, "[display] colour LUT: %s, mix %.0f%% (RFOM_LUT)%c", path, mix * 100.0f, 10);
    return 1;
}

/* Where this present grades: 0 none, 1 before the HDR pass (LUT and / or colour-blind; OLD's HDR shader
 * grades and filters the SDR colour before hdr()), 2 after FXAA and the area pass (SDR: LUT, gamma and / or
 * colour-blind). lut = a LUT is loaded. *gamma and *cvd are what the pass applies. */
static int r1_grade_plan(int hdr_pass, int lut, float* gamma, int* cvd)
{
    *gamma = r1_gamma_for_present(hdr_pass);
    *cvd = r1_cvd_for_present();
    if (hdr_pass) return *cvd || lut ? 1 : 0;
    return *gamma > 0.0f || *cvd || lut ? 2 : 0;
}

/* Entry main, sampler s0, constants b1 (eng_present_pass's fragment buffer; zeros when not set).
 * Built once per mode with "#define R1_CVD <mode>\n#define R1_LUT <0|1>\n" in front (r1_grade_hlsl). */
static const char kR1GradeHLSL[] =
    "Texture2D<float4> src : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "cbuffer R1Grade : register(b1) { float4 k; float4 k2; };\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "float3 s2l(float3 c) { c = saturate(c); return lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c)); }\n"
    "float3 l2s(float3 c) { c = saturate(c); return lerp(c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c)); }\n"
    "float3 cvd(float3 g, float m) {\n"
    "  float3 c = s2l(g);\n"
    "  float3 l = float3(dot(c, float3(17.8824, 43.5161, 4.11935)), dot(c, float3(3.45565, 27.1554, 3.86714)),\n"
    "                    dot(c, float3(0.0299566, 0.184309, 1.46709)));\n"
    "  if (m < 1.5) l.x = 2.02344 * l.y - 2.52581 * l.z; else if (m < 2.5) l.y = 0.494207 * l.x + 1.24827 * l.z;\n"
    "  else l.z = -0.395913 * l.x + 0.801109 * l.y;\n"
    "  float3 s = float3(dot(l, float3(0.0809444479, -0.130504409, 0.116721066)),\n"
    "                    dot(l, float3(-0.0102485335, 0.0540193266, -0.113614708)),\n"
    "                    dot(l, float3(-0.000365296938, -0.00412161469, 0.693511405)));\n"
    "  float3 e = c - s; return l2s(c + float3(0, 0.7 * e.r + e.g, 0.7 * e.r + e.b)); }\n"
    "#if R1_LUT\n"
    "Texture2D<float4> lutt : register(t1);\n"
    "float3 lutf(int3 i) { return lutt.Load(int3(i.y * 16 + i.x, i.z, 0)).rgb; }\n"
    "float3 grade(float3 c) { float3 p = saturate(c) * 15.0; int3 i = min(int3(p), 14); float3 f = p - float3(i);\n"
    "  float3 a = lerp(lerp(lutf(i), lutf(i + int3(1, 0, 0)), f.x), lerp(lutf(i + int3(0, 1, 0)), lutf(i + int3(1, 1, 0)), f.x), f.y);\n"
    "  float3 b = lerp(lerp(lutf(i + int3(0, 0, 1)), lutf(i + int3(1, 0, 1)), f.x), lerp(lutf(i + int3(0, 1, 1)), lutf(i + int3(1, 1, 1)), f.x), f.y);\n"
    "  return lerp(a, b, f.z); }\n"
    "#endif\n"
    "float4 main(VSOut i) : SV_Target {\n"
    "  float3 c = src.Load(int3(i.pos.xy, 0)).rgb;\n"
    "#if R1_LUT\n"
    "  c = grade(c);\n"
    "#endif\n"
    "  if (k.x > 0) c = pow(saturate(c), k.x);\n"
    "  if (R1_CVD > 0) c = cvd(c, R1_CVD);\n"
    "  return float4(c, 1); }\n";

/* The pass's text for one colour-blind mode (0-3), with or without the LUT, into out; 0 if it does not fit. */
static int r1_grade_hlsl(int mode, int lut, char* out, size_t cap)
{
    const int n = snprintf(out, cap, "#define R1_CVD %d\n#define R1_LUT %d\n%s", mode, lut ? 1 : 0, kR1GradeHLSL);
    return n > 0 && (size_t)n < cap;
}

/* V6: OLD RSX_SHARPEN (rsx_d3d12_backend.c blit_init 2493-2494 clamp 0..2, read once; s_blit_hlsl 2336-2340
 * `if (k.x > 0)` 4-neighbour unsharp mask at +-1 source texel, clamp sampler, first in the present pass).
 * CE: its own pass at the source size after FXAA, before the area / HDR pass and the grade pass (OLD: sharpen,
 * LUT, gamma, colour-blind, hdr). The mask is linear, so sharpening the source and then scaling it equals
 * OLD's per-output-pixel mask up to the saturate. The amount is baked in (no constants: one block per frame).
 * Engine default 0 as OLD (the launcher writes 0.25); RFOM_SHARPEN_PASS=0 turns the pass off. */
static int r1_sharpen_pass_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_SHARPEN_PASS"); on = !(e && !strcmp(e, "0")); }
    return on;
}
/* OLD's value; > 0 = the pass runs */
static float r1_sharpen_amount(void)
{
    const char* e = getenv("RSX_SHARPEN"); float s = e ? (float)atof(e) : 0.0f;
    if (s < 0.0f) s = 0.0f; if (s > 2.0f) s = 2.0f;
    return r1_sharpen_pass_on() ? s : 0.0f;
}
static const char kR1SharpenHLSL[] =
    "Texture2D<float4> src : register(t0);\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "float3 at(int2 p, int2 m) { return src.Load(int3(clamp(p, int2(0, 0), m), 0)).rgb; }\n"
    "float4 main(VSOut i) : SV_Target {\n"
    "  uint w, h; src.GetDimensions(w, h); const int2 m = int2(w, h) - 1; const int2 p = int2(i.pos.xy);\n"
    "  float3 c = at(p, m);\n"
    "  float3 n = at(p + int2(0, -1), m) + at(p + int2(0, 1), m)\n"
    "           + at(p + int2(-1, 0), m) + at(p + int2(1, 0), m);\n"
    "  c = saturate(c + R1_SHARP * (c * 4 - n) * 0.5);\n"
    "  return float4(c, 1); }\n";
/* The sharpen pass's text for amount s (exact float in the define), into out; 0 if it does not fit or s <= 0. */
static int r1_sharpen_hlsl(float s, char* out, size_t cap)
{
    if (!(s > 0.0f)) return 0;
    const int n = snprintf(out, cap, "#define R1_SHARP %.9g\n%s", (double)s, kR1SharpenHLSL);
    return n > 0 && (size_t)n < cap;
}
#endif