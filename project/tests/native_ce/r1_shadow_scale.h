/* V11: OLD's RFOM_SHADOW_SCALE (rsx_d3d12_backend.c aux_scale / surf_screen_shaped / surf_pass_scale) on the
 * Vulkan engine. Fall of Man's screen-space targets are all 16:9 (scene, 320x192 bloom, 80x48 blur chain);
 * every other target is a light-space map (64x64 to 800x800, any aspect). A target whose aspect is within
 * 12% of the display's (or is the display size) keeps RSX_SCALE; the others take the aux scale.
 * Aux = RSX_SHADOW_SCALE when > 0 (play.py: OLD's clamp(RFOM_SHADOW_SCALE or min(RSX_RES_SCALE, 2), 1, res),
 * taken before the upscale fit, so it may exceed RSX_SCALE), else min(RSX_SCALE, 2) -- RSX_SCALE itself at <= 2.
 * R1_CE_SHADOW_SCALE=0 = CE's single scale.
 * OLD pins a target to the main scale when a WPOS-reading program draws into it (WPOS is divided by the main
 * scale). Here such a pass, or one whose depth target has another scale than its colour target, turns the aux
 * scale off and rebuilds the targets at the next display reload ("[SHADOWSCALE] off").
 * Texel-addressed sampling needs no pin: CE divides by the guest size (rsx_draw_engine.c unnorm_dim). */
#ifndef R1_SHADOW_SCALE_H
#define R1_SHADOW_SCALE_H
#include <stdio.h>
#include <stdlib.h>

static float s_r1_aux = 1.0f;          /* the aux scale; == s_scale when off */
static float s_r1_pass_fx = 1.0f;      /* the scale of the pass being encoded (eng_vp_sc) */
static int s_r1_aux_killed;
static volatile long s_r1_aux_rescale;

static float r1_ss_aux_for(float s, const char* off, const char* given)
{
    if (off && off[0] == '0') return s;
    const float g = (given && *given) ? (float)atof(given) : 0.0f;
    if (g >= 0.25f && g <= 8.0f) return g;
    return s < 2.0f ? s : 2.0f;
}

static int r1_ss_screen_shaped(unsigned w, unsigned h, unsigned dw, unsigned dh)
{
    if (!dw || !dh) { dw = 1280u; dh = 720u; }
    if (!w || !h || (w == dw && h == dh)) return 1;
    const float a = ((float)w * (float)dh) / ((float)h * (float)dw);
    return a > 0.88f && a < 1.12f;
}

/* The scale of a new target that scales at all (RSX_SCALE_MIN and RSX_SCALE != 1 already checked). */
static float r1_ss_fx(unsigned w, unsigned h, float s, float aux, int killed, unsigned dw, unsigned dh)
{
    if (killed || aux == s || r1_ss_screen_shaped(w, h, dw, dh)) return s;
    return aux;
}

static unsigned r1_sc_dimf(unsigned v, float f) { unsigned r = (unsigned)((float)v * f + 0.5f); return v && !r ? 1u : r; }
static unsigned r1_sc_posf(unsigned v, float f) { return (unsigned)((float)v * f + 0.5f); }
static void r1_sc_rectf(unsigned* x, unsigned* y, unsigned* w, unsigned* h, float f)
{
    const unsigned x0 = r1_sc_posf(*x, f), y0 = r1_sc_posf(*y, f), x1 = r1_sc_posf(*x + *w, f), y1 = r1_sc_posf(*y + *h, f);
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}

static void r1_ss_read(float s)
{
    const float a = r1_ss_aux_for(s, getenv("R1_CE_SHADOW_SCALE"), getenv("RSX_SHADOW_SCALE"));
    if (a != s_r1_aux && a != s && !s_r1_aux_killed)
        fprintf(stderr, "[SHADOWSCALE] shadow-map surfaces at x%.2f, screen surfaces at x%.2f\n", a, s);
    s_r1_aux = a;
}

/* A pass at pass_fx (its first colour target, or its depth) with a WPOS-reading program or not, and its real
 * depth target's scale (pass_fx without one). Returns 1 when the aux scale was turned off. */
static int r1_ss_check(float s, float pass_fx, int wpos, float depth_fx)
{
    /* Aux x1 targets are unscaled ones: WPOS gets the undivided build, as for CE's small targets. */
    if (s_r1_aux_killed || s_r1_aux == s || s_r1_aux == 1.0f) return 0;
    const int aux = pass_fx == s_r1_aux, zaux = depth_fx == s_r1_aux;
    const char* why = (aux && wpos) ? "a fragment program drawing into one reads WPOS"
                     : (depth_fx != pass_fx && (aux || zaux)) ? "a pass's colour and depth targets differ in scale" : NULL;
    if (!why) return 0;
    s_r1_aux_killed = 1;
    s_r1_aux_rescale = 1;
    fprintf(stderr, "[SHADOWSCALE] off: %s; every target at x%.2f from the next frame\n", why, s);
    return 1;
}

static int r1_ss_take_rescale(void)
{
    if (!s_r1_aux_rescale) return 0;
    s_r1_aux_rescale = 0;
    return 1;
}
#endif
