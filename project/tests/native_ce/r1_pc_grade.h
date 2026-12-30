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

/* Where this present grades: 0 none, 1 before the HDR pass (colour-blind only), 2 after FXAA and the area
 * pass (SDR: gamma and / or colour-blind). *gamma and *cvd are what the pass applies. */
static int r1_grade_plan(int hdr_pass, float* gamma, int* cvd)
{
    *gamma = r1_gamma_for_present(hdr_pass);
    *cvd = r1_cvd_for_present();
    if (hdr_pass) return *cvd ? 1 : 0;
    return *gamma > 0.0f || *cvd ? 2 : 0;
}

/* Entry main, sampler s0, constants b1 (eng_present_pass's fragment buffer; zeros when not set).
 * Built once per mode with "#define R1_CVD <mode>\n" in front (r1_grade_hlsl). */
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
    "float4 main(VSOut i) : SV_Target {\n"
    "  float3 c = src.Load(int3(i.pos.xy, 0)).rgb;\n"
    "  if (k.x > 0) c = pow(saturate(c), k.x);\n"
    "  if (R1_CVD > 0) c = cvd(c, R1_CVD);\n"
    "  return float4(c, 1); }\n";

/* The pass's text for one mode (0-3) into out; 0 if it does not fit. */
static int r1_grade_hlsl(int mode, char* out, size_t cap)
{
    const int n = snprintf(out, cap, "#define R1_CVD %d\n%s", mode, kR1GradeHLSL);
    return n > 0 && (size_t)n < cap;
}
#endif