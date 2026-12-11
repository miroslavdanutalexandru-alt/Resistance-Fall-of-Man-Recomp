/*
 * audio_post.h - last steps of cellAudio.c's mix (one block, interleaved float, after the master volume,
 * before the hard clip).
 *
 * audio_fade_block: the background mute fades instead of cutting (PORT_AUDIO_FADE, default on). The gain *gp
 *   moves toward 0 (muted) or 1 by step per sample, so a full fade takes 1/step samples (AUDIO_FADE_SAMPLES =
 *   150 ms at 48 kHz). Returns 1 while the gain is 0 and the target is mute: the device may be told "silent".
 * audio_hfcut_*: optional high-frequency cut for listeners with tinnitus or sensitive hearing
 *   (PORT_AUDIO_HFCUT = cutoff in Hz, 0 = off). A 2nd-order Butterworth low-pass (RBJ cookbook, Q = 0.7071,
 *   12 dB per octave) per channel, transposed direct form II.
 */
#ifndef AUDIO_POST_H
#define AUDIO_POST_H

#include <math.h>

#define AUDIO_FADE_SAMPLES 7200u   /* 150 ms at 48 kHz */
#define AUDIO_POST_MAX_CH 8u

static inline int audio_fade_block(float* buf, unsigned ns, unsigned oc, float* gp, int mute)
{
    const float step = 1.0f / (float)AUDIO_FADE_SAMPLES, target = mute ? 0.0f : 1.0f;
    float g = *gp;
    if (g == target) {
        if (g == 0.0f) for (unsigned i = 0; i < ns * oc; i++) buf[i] = 0.0f;
        return mute;
    }
    for (unsigned i = 0; i < ns; i++) {
        if (g < target) { g += step; if (g > target) g = target; }
        else if (g > target) { g -= step; if (g < target) g = target; }
        for (unsigned o = 0; o < oc; o++) buf[i * oc + o] *= g;
    }
    *gp = g;
    return mute && g == 0.0f;
}

typedef struct { float b0, b1, b2, a1, a2; float z1[AUDIO_POST_MAX_CH], z2[AUDIO_POST_MAX_CH]; int on; } AudioHfCut;

static inline void audio_hfcut_init(AudioHfCut* f, float cutoff_hz, float rate_hz)
{
    for (unsigned c = 0; c < AUDIO_POST_MAX_CH; c++) f->z1[c] = f->z2[c] = 0.0f;
    f->on = cutoff_hz > 0.0f && cutoff_hz < rate_hz * 0.45f;
    if (!f->on) return;
    const float w = 2.0f * 3.14159265f * cutoff_hz / rate_hz, cs = cosf(w), al = sinf(w) / (2.0f * 0.70710678f);
    const float a0 = 1.0f + al;
    f->b0 = (1.0f - cs) * 0.5f / a0; f->b1 = (1.0f - cs) / a0; f->b2 = f->b0;
    f->a1 = -2.0f * cs / a0; f->a2 = (1.0f - al) / a0;
}

static inline void audio_hfcut_block(AudioHfCut* f, float* buf, unsigned ns, unsigned oc)
{
    if (!f->on) return;
    const unsigned nch = oc < AUDIO_POST_MAX_CH ? oc : AUDIO_POST_MAX_CH;
    for (unsigned o = 0; o < nch; o++) {
        float z1 = f->z1[o], z2 = f->z2[o];
        for (unsigned i = 0; i < ns; i++) {
            const float x = buf[i * oc + o], y = f->b0 * x + z1;
            z1 = f->b1 * x - f->a1 * y + z2;
            z2 = f->b2 * x - f->a2 * y;
            buf[i * oc + o] = y;
        }
        /* flush denormals after silence */
        f->z1[o] = fabsf(z1) < 1e-20f ? 0.0f : z1; f->z2[o] = fabsf(z2) < 1e-20f ? 0.0f : z2;
    }
}

#endif
