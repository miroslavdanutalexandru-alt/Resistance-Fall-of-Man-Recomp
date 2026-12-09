/*
 * audio_limit.h - the output peak limiter of cellAudio.c (one mixed block, interleaved float, before the hard clip).
 *
 * The 7.1 -> stereo fold adds centre, LFE and four surrounds into each side (gains summing to ~3), so loud
 * passages went far past full scale; the limiter pulls the gain down so the block peaks at AUDIO_LIM_CEIL and
 * lets it recover over ~0.3 s (1 - g shrinks by 2 % per 256 samples).
 *
 * audio_limit_block_step: the old limiter (AUDIO_LIMIT_SMOOTH=0). A block that needs less gain gets it from
 *   sample 0 on: a gain step of up to several dB at a block boundary, block after block while the limiter
 *   holds -- a click train exactly where it works (R2 #12 crackle). Only the release was ramped.
 * audio_limit_block_smooth: the gain is continuous: a straight line between points every AUDIO_LIM_SUB samples.
 *   Each point is the released gain, lowered to what the sub-blocks on both sides of it allow, so the gain is
 *   already down when a loud sub-block starts (the block is known in full before output). The block's last
 *   point doesn't release (the next block is likely as loud). A block louder from its first samples than the
 *   previous one allowed comes down over AUDIO_LIM_ATTACK samples, never above what its first sub-block
 *   allows (a single gain step at that block start, like the old limiter there, so nothing clips). Test (tests/test_audio_limit.c, 120 s loud synthetic mix): gain
 *   steps > 0.05 per sample 388 -> 24 (only at those loud block starts), click energy 13.8 -> 2.2, samples over
 *   the ceiling 2646 -> 0, clipped 52 -> 0.
 * Both return 1 when the limiter turned the gain down in this block (the 5 s [audio] "limited" count).
 */
#ifndef AUDIO_LIMIT_H
#define AUDIO_LIMIT_H

#include <math.h>

#define AUDIO_LIM_CEIL 0.97f
#define AUDIO_LIM_SUB 32u
#define AUDIO_LIM_MAX_SUB 64u   /* blocks up to 2048 samples */
#ifndef AUDIO_LIM_ATTACK
#define AUDIO_LIM_ATTACK 16u    /* see audio_limit_block_smooth */
#endif

static inline float audio_lim_peak(const float* b, unsigned n)
{
    float pk = 0.0f;
    for (unsigned i = 0; i < n; i++) { const float a = b[i] < 0 ? -b[i] : b[i]; if (a > pk) pk = a; }
    return pk;
}

static inline int audio_limit_block_step(float* buf, unsigned ns, unsigned oc, float* gp)
{
    const float g = *gp;
    const float pk = audio_lim_peak(buf, ns * oc);
    int limited = 0;
    float target = (pk * g > AUDIO_LIM_CEIL) ? AUDIO_LIM_CEIL / pk : g;
    if (target >= g) target = g + (1.0f - g) * 0.02f;     /* release */
    else limited = 1;
    if (target > 1.0f) target = 1.0f;
    for (unsigned i = 0; i < ns; i++) {
        const float t = i < 64 ? (float)i / 64.0f : 1.0f;
        const float gg = target < g ? target : g + (target - g) * t;   /* down: at once */
        for (unsigned o = 0; o < oc; o++) buf[i * oc + o] *= gg;
    }
    *gp = target;
    return limited;
}

static inline int audio_limit_block_smooth(float* buf, unsigned ns, unsigned oc, float* gp)
{
    const unsigned S = AUDIO_LIM_SUB;
    unsigned nsub = (ns + S - 1) / S;
    if (nsub > AUDIO_LIM_MAX_SUB) nsub = AUDIO_LIM_MAX_SUB;
    if (!nsub) return 0;
    float req[AUDIO_LIM_MAX_SUB], e[AUDIO_LIM_MAX_SUB + 1], rmin = 1.0f;
    for (unsigned j = 0; j < nsub; j++) {
        const unsigned a = j * S, n = (j + 1 == nsub ? ns : a + S) - a;
        const float pk = audio_lim_peak(buf + a * oc, n * oc);
        req[j] = pk > AUDIO_LIM_CEIL ? AUDIO_LIM_CEIL / pk : 1.0f;
        if (req[j] < rmin) rmin = req[j];
    }
    /* the old release per 256 samples (1 - g shrinks by 2 %), per sub-block */
    const float rel = powf(0.98f, (float)S / 256.0f);
    int limited = 0;
    e[0] = *gp;
    for (unsigned j = 0; j < nsub; j++) {
        const float up = 1.0f - (1.0f - e[j]) * rel;
        float v = up;
        if (v > req[j]) v = req[j];
        if (j + 1 < nsub && v > req[j + 1]) v = req[j + 1];
        if (v < up) limited = 1;
        if (j + 1 == nsub && v > e[j]) v = e[j];   /* the next block is unknown: no release into it */
        if (j + 1 == nsub && v > rmin) v = rmin;   /* and it is likely as loud as this one */
        if (v > 1.0f) v = 1.0f;
        e[j + 1] = v;
    }
    for (unsigned j = 0; j < nsub; j++) {
        const unsigned a = j * S, n = (j + 1 == nsub ? ns : a + S) - a;
        const float d = (e[j + 1] - e[j]) / (float)n;
        /* a block louder from its start than the last one allowed: the gain comes down over the first
         * AUDIO_LIM_ATTACK samples, capped at what sub-block 0 allows (one step at the block start, no clip) */
        const int cap0 = j == 0 && e[0] > req[0];
        const unsigned na = (cap0 && n > AUDIO_LIM_ATTACK) ? AUDIO_LIM_ATTACK : n;
        const float da = (e[j + 1] - e[j]) / (float)na;
        for (unsigned k = 0; k < n; k++) {
            float gg = na < n ? (k < na ? e[j] + da * (float)k : e[j + 1]) : e[j] + d * (float)k;
            if (cap0 && gg > req[0]) gg = req[0];
            for (unsigned o = 0; o < oc; o++) buf[(a + k) * oc + o] *= gg;
        }
    }
    *gp = e[nsub];
    return limited;
}

#endif
