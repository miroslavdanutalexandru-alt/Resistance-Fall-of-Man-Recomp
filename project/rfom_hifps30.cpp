/* RFOM_HIFPS30: 30 Hz tick + swarmer leap fix (D:\Games\tmp\audit\docs\R1_CORRECTNESS_PATCHES.md §1, §3).
 * Game clock as in rfom_ai_rate.h: frame counter 0x10330BD0, clamped step 0x10330B74 (s). */
#include "rfom_hifps30.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <intrin.h>

extern "C" uint8_t* vm_base;
static float rd_f(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); v = _byteswap_ulong(v); float f; memcpy(&f, &v, 4); return f; }
static uint32_t rd_u(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return _byteswap_ulong(v); }

static int env_on(const char* n, int def) { const char* e = getenv(n); return e ? atoi(e) != 0 : def; }
extern "C" int rfom_hf_on(int which)
{
    static int s[RFOM_HF_COUNT] = { -1, -1, -1, -1 }, master = -1;
    static const char* names[RFOM_HF_COUNT] = { "RFOM_HIFPS_LEAP", "RFOM_HIFPS_TIMER", "RFOM_HIFPS_MARKS", "RFOM_HIFPS_FIRE" };
    static const int defs[RFOM_HF_COUNT] = { 1, 0, 0, 0 };
    if (master < 0) master = env_on("RFOM_HIFPS30", 1);
    if (s[which] < 0) s[which] = env_on(names[which], defs[which]);
    return master && s[which];
}

/* callers run on the game's main PPU thread (like rfom_ai_rr), so no lock */
static uint32_t s_frame = 0xFFFFFFFFu; static double s_acc; static int s_tick = 1; static float s_step;
static void hf_update(void)
{
    const uint32_t f = rd_u(0x10330BD0);
    if (f == s_frame) return;
    s_frame = f; s_step = rd_f(0x10330B74);
    const double T = 1.0 / 30.0;
    if (!(s_step > 0.f) || s_step >= 0.98 * T) { s_acc = 0; s_tick = 1; return; }   /* 30 fps or slower: as before */
    s_acc += s_step;
    if (s_acc >= T - 1e-5) { s_tick = 1; s_acc -= T; if (s_acc > T) s_acc = 0; } else s_tick = 0;
}
extern "C" int   rfom_hf_tick(void) { hf_update(); return s_tick; }
extern "C" float rfom_hf_step(void) { hf_update(); return s_step; }

/* Swarmer leap. Layer object (175728 r31 / 172254 r31): +0x200 block; block +0xA0 kind -> ld32 = clip,
 * +0xAC time, +0xB0 previous time (16A990), +0xB4 speed; clip +0x48 exit mark. Leftover = layer+0x220.
 * The game stores AC - mark there and 175728's flag-0x20 path starts the next clip at sync + leftover,
 * so at >30 fps the leap starts lower. Replace it with the overshoot on the clip's own 30 Hz grid. */
struct LeapRec { uint32_t obj, blk, clip; float a0, b4; };
static LeapRec s_leap[1024];
static inline LeapRec& leap_slot(uint32_t o) { return s_leap[(o >> 4) & 1023]; }

extern "C" void rfom_hf_leap_rec(uint64_t obj)             /* 175728 epilogue: a new layer starts */
{
    const uint32_t o = (uint32_t)obj; if (!o) return;
    const uint32_t blk = rd_u(o + 0x200), kind = blk ? rd_u(blk + 0xA0) : 0;
    LeapRec& r = leap_slot(o);
    r.obj = o; r.blk = blk; r.clip = kind ? rd_u(kind) : 0;
    r.a0 = blk ? rd_f(blk + 0xAC) : 0.f; r.b4 = blk ? rd_f(blk + 0xB4) : 0.f;
}

extern "C" float rfom_hf_leap_left(uint64_t obj, float left) /* 172254 / 1724A4: store of layer+0x220 */
{
    if (!rfom_hf_on(RFOM_HF_LEAP)) return left;
    const float stp = rfom_hf_step(); if (!(stp > 0.f) || stp >= 0.98f / 30.f) return left;
    const uint32_t o = (uint32_t)obj, blk = rd_u(o + 0x200), kind = blk ? rd_u(blk + 0xA0) : 0;
    const uint32_t clip = kind ? rd_u(kind) : 0;
    const LeapRec& r = leap_slot(o);
    if (!clip || r.obj != o || r.blk != blk || r.clip != clip) return left;
    const float v = rd_f(blk + 0xB4), ac = rd_f(blk + 0xAC), b0 = rd_f(blk + 0xB0);
    if (!(v > 0.f) || v != r.b4) return left;                                   /* speed changed */
    if (fabsf((ac - b0) - v * stp) > 1e-4f * (1.f + v)) return left;            /* ratio mode / time scale */
    const double mark = rd_f(clip + 0x48), s = (double)(float)(v * (1.f / 30.f));
    double k = ceil((mark - r.a0) / s - 1e-6); if (k < 1) k = 1;
    const float l30 = (float)(r.a0 + k * s - mark);
    if (!(l30 >= 0.f) || l30 > fmax(0.0, (double)r.a0 - mark) + s + 1e-5) return left;
    return l30;
}
