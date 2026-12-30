/* V12: OLD R1's texture LOD bias for the CE Vulkan samplers.
 * OLD rsx_d3d12_backend.c (guest static samplers, MipLODBias on every unit):
 *   PORT_UPSCALE_LOD_BIAS=off|auto|nv|<n> overrides RSX_LOD_BIAS; auto / nv are log2 of the upscale ratio,
 *   i.e. 0 here (CE R1 has no upscaler: ratio 1). RSX_LOD_BIAS=<n> sets it; unset / "auto" = 0 without an
 *   upscaler. Clamped to -2..2. With no upscaler RSX_LOD_BIAS_SCENE / the split-screen rule leave a hand-set
 *   bias on every sampler, so it applies to all of them here as well.
 * The draw engine's own SET_TEXTURE_FILTER bias (RSX_TEX_LOD_BIAS=1, 0 otherwise) is added on top; CE
 * computed it but its Vulkan sampler never applied it. */
#ifndef R1_LOD_BIAS_H
#define R1_LOD_BIAS_H
#include <stdlib.h>

static int r1_lb_streq_i(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return *a == *b;
}

/* port_dlss_quality.h pdq_lod_parse + pdq_lod_bias at ratio 1: 1 = set (value in *v), 0 = unset/garbage */
static int r1_lb_port_upscale(const char* s, float* v)
{
    *v = 0.0f;
    if (!s) return 0;
    while (*s == ' ') s++;
    if (!*s) return 0;
    if (r1_lb_streq_i(s, "off") || r1_lb_streq_i(s, "auto") || r1_lb_streq_i(s, "output") ||
        r1_lb_streq_i(s, "nv") || r1_lb_streq_i(s, "auto-1") || r1_lb_streq_i(s, "output-1")) return 1;
    {
        char* end = NULL;
        const double d = strtod(s, &end);
        if (end != s && (!*end || *end == ' ') && d == d) { *v = (float)d; return 1; }
    }
    return 0;
}

static float r1_lod_bias_parse(const char* port_upscale, const char* rsx_lod_bias)
{
    float b = 0.0f;
    if (r1_lb_port_upscale(port_upscale, &b)) {
        if (b < -2.0f) b = -2.0f;
        if (b > 2.0f) b = 2.0f;
    }
    else if (rsx_lod_bias) b = (float)atof(rsx_lod_bias);   /* "auto" -> 0, OLD's auto without an upscaler */
    if (b < -2.0f) b = -2.0f;
    if (b > 2.0f) b = 2.0f;
    return b;
}

static float r1_lod_bias_global(void)
{
    static int done;
    static float b;
    if (!done) { b = r1_lod_bias_parse(getenv("PORT_UPSCALE_LOD_BIAS"), getenv("RSX_LOD_BIAS")); done = 1; }
    return b;
}

/* guest + global, clamped to the device limit (and to the 12-bit key field), on a 1/256 grid */
static float r1_lod_bias_total(float guest, float global, float limit)
{
    float t = guest + global;
    if (t != t) t = 0.0f;
    float m = limit < 2047.0f / 256.0f ? limit : 2047.0f / 256.0f;
    if (!(m >= 0.0f)) m = 0.0f;
    if (t > m) t = m;
    if (t < -m) t = -m;
    {
        const int q = (int)(t * 256.0f + (t >= 0.0f ? 0.5f : -0.5f));
        return (float)q / 256.0f;
    }
}

/* key bits 44..55 (free in eng_sampler_slot's key): 0 bias = 0 bits, so default keys are unchanged */
static unsigned long long r1_lod_bias_keybits(float total)
{
    const int q = (int)(total * 256.0f + (total >= 0.0f ? 0.5f : -0.5f));
    return (unsigned long long)((unsigned)q & 0xFFFu) << 44;
}
#endif
