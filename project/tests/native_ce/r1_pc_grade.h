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

/* Entry main, sampler s0, constants b1 (eng_present_pass's fragment buffer). */
static const char kR1GradeHLSL[] =
    "Texture2D<float4> src : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "cbuffer R1Grade : register(b1) { float4 k; float4 k2; };\n"
    "struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "float4 main(VSOut i) : SV_Target {\n"
    "  float3 c = src.Load(int3(i.pos.xy, 0)).rgb;\n"
    "  if (k.x > 0) c = pow(saturate(c), k.x);\n"
    "  return float4(c, 1); }\n";
#endif
