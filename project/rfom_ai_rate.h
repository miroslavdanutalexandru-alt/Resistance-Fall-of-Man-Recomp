/* RFOM_AI_RATE30: the AI round-robin keeps the PS3's 30 Hz cadence.
 *
 * game.elf spreads AI thinking over frames: an agent runs its re-path /
 * target / perception checks when frame % P == phase (P = 16 from its only
 * writer, ppu_recomp_003 func_0020316C's caller; phase = u16 at +0x264 /
 * +0x2A4). The frame is the game clock's counter (0x10330B40 +0x90), +1 per
 * unpaused clock tick (func_001EAA40). On the PS3 that is 30 per second: each
 * agent checked every 16/30 s. At 60 fps it ran twice as often.
 *
 * This replaces "frame" by a 30 Hz tick count built from the clock's own
 * unpaused timebase ticks (0x10330BA8, the +0x50 sub-timer's u64 total):
 * a frame whose clamped step reaches 1/30 s (or that completes 1/30 s of
 * accumulated steps) is a tick frame and returns tick % P; other frames
 * return RFOM_AI_NONE, which no u16 phase equals. At <= 30 fps every frame
 * steps >= 1/30 s, so tick == frame and the result is the original value;
 * at 60 fps every 2nd frame ticks and every phase still comes up once per
 * P ticks. Pure logic (unit test: tests/ai_rate_test.c). */
#ifndef RFOM_AI_RATE_H
#define RFOM_AI_RATE_H
#include <stdint.h>

#define RFOM_AI_NONE 0xFFFFFFFFull
#define RFOM_AI_STEP 2660000ull          /* 1/30 s of the 79.8 MHz timebase */
#define RFOM_AI_THR  2606800ull          /* 0.98 x step: float clamp rounding */

typedef struct {
    int      init;
    uint32_t frame;      /* clock frame counter last seen */
    uint64_t ticks;      /* clock unpaused timebase ticks at that frame */
    uint64_t carry;      /* timebase ticks since the last 30 Hz tick */
    uint32_t tick;       /* the 30 Hz frame count */
    int      ticked;     /* this frame is a tick frame */
} rfom_ai_rr_state;

/* one clock frame of `d` ticks */
static inline void rfom_ai_rr_frame(rfom_ai_rr_state* s, uint64_t d)
{
    s->carry += d;
    if (s->carry >= RFOM_AI_THR) {
        s->tick++;
        s->ticked = 1;
        s->carry = s->carry > RFOM_AI_STEP ? s->carry - RFOM_AI_STEP : 0;
        if (s->carry >= RFOM_AI_THR) s->carry = 0;   /* a long frame is one tick, as on the PS3 */
    } else s->ticked = 0;
}

/* frame / ticks: the clock's counter and tick total now; p: the period;
 * orig: the game's frame - frame / p * p. */
static inline uint64_t rfom_ai_rr_eval(rfom_ai_rr_state* s, uint32_t frame, uint64_t ticks, uint32_t p, uint64_t orig)
{
    if (!p) return orig;
    if (!s->init || frame != s->frame) {
        const uint32_t n = frame - s->frame;
        if (!s->init || n > 8 || ticks < s->ticks) {
            /* first use, a reload or a long gap: restart in step with the frame */
            s->init = 1; s->tick = frame; s->carry = 0; s->ticked = 1;
        } else {
            const uint64_t d = ticks - s->ticks;
            for (uint32_t i = 0; i < n; i++)
                rfom_ai_rr_frame(s, d / n + (i + 1 == n ? d % n : 0));
        }
        s->frame = frame; s->ticks = ticks;
    }
    return s->ticked ? (uint64_t)(s->tick % p) : RFOM_AI_NONE;
}

#endif
