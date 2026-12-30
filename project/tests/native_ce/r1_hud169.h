/* C3: OLD RSX_HUD_FIX (old name RFOM_HUD_169) and RFOM_HUD_EDGES (rsx_d3d12_backend.c 2906-2932,
 * 10786-10840, 15608-15640; classifier fg_hud_why / fg_hud_blend in rsx_dlssg_hud.inc) for the CE
 * draw engine.
 *
 * While the present stretches the 16:9 guest frame to a wider screen (s_stretch > 1.01, Hor+), a
 * display-buffer draw the HUD classifier takes for HUD, after the frame's 3D scene (a depth-writing
 * display-buffer draw), is squeezed around the centre by the same ratio, so after the stretch it sits
 * undistorted in a centred 16:9 area. RFOM_HUD_EDGES: a draw of at most 12 vertices whose screen extent
 * (its vertex program run on the CPU, r1_vp_cpu.h = OLD rsx_vp_cpu.h) reaches the left or right 2% of
 * the frame keeps that side at the edge, and the guest scissor moves with the draw.
 *
 * CE maps the guest viewport in the vertex epilogue (xf) over a full-target host viewport, so OLD's
 * viewport change is the same pixel map X' = a X + b applied to xf. */
#ifndef R1_HUD169_H
#define R1_HUD169_H
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include "r1_vp_cpu.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

/* RSX_HUD_FIX (RFOM_HUD_169 when unset): default on, "0" = the HUD stretched with the picture. */
static int r1_hud169_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("RSX_HUD_FIX");
        if (!e || !*e) e = getenv("RFOM_HUD_169");
        on = !(e && *e == '0');
        if (e && *e) fprintf(stderr, "[display] RSX_HUD_FIX=%s: HUD %s on ultrawide\n", e,
                             on ? "kept in a centred 16:9 area" : "stretched with the picture");
    }
    return on;
}
/* RFOM_HUD_EDGES: default on, "0" = every HUD draw squeezed. */
static int r1_hud_edges_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_HUD_EDGES"); on = !(e && *e == '0'); }
    return r1_hud169_on() && on;
}

/* A GCM blend factor as OLD's gl_blend_factor_d3d saw it: 1 ONE (also every unknown value),
 * 2 SRC_ALPHA, 3 ONE_MINUS_SRC_ALPHA, 0 anything else. */
static int r1_hud_factor(unsigned f)
{
    switch (f & 0xFFFFu) {
    case 0x0000: case 0x0300: case 0x0301: case 0x0304: case 0x0305: case 0x0306: case 0x0307:
    case 0x0308: case 0x8001: case 0x8002: case 0x8003: case 0x8004: return 0;
    case 0x0302: return 2;
    case 0x0303: return 3;
    default: return 1;
    }
}

typedef struct {
    int fixed;                 /* no guest program pair (OLD: no fp_addr) */
    unsigned n_targets;        /* colour targets bound (OLD: one RT, no MRT) */
    unsigned depth_write, depth_test, depth_func, stencil;
    unsigned color_mask;       /* NV40 COLOR_MASK: B [0:7], G [8:15], R [16:23], A [24:31] */
    int samples_target;        /* a sampled unit names a colour target or a display buffer */
    unsigned blend, sf_rgb, df_rgb, eq_rgb;
} r1_hud_draw;

/* OLD fg_hud_why: 0 = a HUD draw, otherwise why not. */
static int r1_hud_why(const r1_hud_draw* d)
{
    if (d->fixed || d->n_targets != 1) return 1;
    if (d->depth_write) return 2;
    if (d->depth_test && d->depth_func != 0x0207u) return 3;   /* a real depth test (not ALWAYS) */
    if (d->stencil) return 4;
    if (!((d->color_mask >> 16) & 0xFFu) || !((d->color_mask >> 8) & 0xFFu) || !(d->color_mask & 0xFFu)) return 5;
    if (d->samples_target) return 7;
    if (!d->blend) return 8;
    const unsigned e = d->eq_rgb & 0xFFFFu;
    if (e == 0x8007u || e == 0x8008u || e == 0x800Au || e == 0x800Bu) return 8;   /* not ADD */
    const int s = r1_hud_factor(d->sf_rgb), t = r1_hud_factor(d->df_rgb);
    if (!(s == 2 || s == 1) || !(t == 3 || t == 1)) return 8;
    return 0;
}

/* The draw's NDC x extent over its n compact vertices (stride bytes, float4 per attribute at
 * slot_by_attr[a] * 16): OLD hud_bbox_record. xf = the CE epilogue (x scale xf[0], offset xf[4]).
 * 0 when the program can't be evaluated exactly or a vertex is behind the eye. */
static int r1_hud_extent(const unsigned char* uc, unsigned n_instr, const float* consts,
                         const unsigned char* verts, unsigned n, unsigned stride, const signed char* slot_by_attr,
                         const float* xf, float* out_x0, float* out_x1)
{
    float x0 = 3.0e38f, x1 = -3.0e38f;
    for (unsigned k = 0; k < n; k++) {
        float v[16][4], o[4];
        vpcpu_attr_default(v);
        for (int i = 0; i < 16; i++)
            if (slot_by_attr[i] >= 0) memcpy(v[i], verts + (size_t)k * stride + (size_t)slot_by_attr[i] * 16u, 16);
        if (!vpcpu_run(uc, n_instr, consts, (const float (*)[4])v, o)) return 0;
        const float w = o[3];
        if (!(w > 1e-6f)) return 0;
        const float x = (o[0] * xf[0] + w * xf[4]) / w;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
    }
    if (!(x1 > x0)) return 0;
    *out_x0 = x0; *out_x1 = x1;
    return 1;
}

/* OLD's squeezed viewport as a pixel map X' = a X + b over a target W wide; with an extent
 * (NDC x0n..x1n) the RFOM_HUD_EDGES rule. */
static void r1_hud_map(float m, float W, int ext, float x0n, float x1n, float* a, float* b)
{
    const float cx = W * 0.5f;
    *a = 1.0f / m;
    *b = cx - cx / m;
    if (!ext) return;
    const float X0 = (x0n + 1.0f) * 0.5f * W, X1 = (x1n + 1.0f) * 0.5f * W;
    const int el = X0 <= W * 0.02f, er = X1 >= W * 0.98f;
    if ((el || er) && X1 - X0 > 0.5f) {
        const float L = el ? X0 : cx + (X0 - cx) / m, R = er ? X1 : cx + (X1 - cx) / m;
        const float k = (R - L) / (X1 - X0);
        *a = k;
        *b = L - X0 * k;
    }
}

/* The map applied to the epilogue: NDC x' = 2 (a X + b) / W - 1 with X = (x + 1) W / 2. */
static void r1_hud_apply_xf(float* xf, float a, float b, float W)
{
    xf[0] = a * xf[0];
    xf[4] = a * xf[4] + (a + 2.0f * b / W - 1.0f);
}

/* The guest scissor moved with the draw (OLD: left/right through the new viewport, clamped to
 * the frame). CE reads a zero width as "no scissor", so an emptied one keeps 1 pixel. */
static void r1_hud_scissor(float a, float b, float W, unsigned* sx, unsigned* sw)
{
    long l = (long)floorf(a * (float)*sx + b + 0.5f);
    long r = (long)floorf(a * (float)(*sx + *sw) + b + 0.5f);
    if (l < 0) l = 0;
    if (r > (long)W) r = (long)W;
    if (l >= (long)W) l = (long)W - 1;
    if (r <= l) r = l + 1;
    *sx = (unsigned)l;
    *sw = (unsigned)(r - l);
}
#endif
