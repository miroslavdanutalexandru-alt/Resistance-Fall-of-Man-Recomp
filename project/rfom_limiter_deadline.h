/* RFOM_LIMITER_DEADLINE (project/stubs.cpp rfom_frame_wait_impl): the frame
 * limiter's wait end on a fixed deadline grid instead of "period after the
 * previous flip's stamp". The stamp (game.elf func_001E5D0C, u64 at last_ea) is
 * taken after the flip call, so the old wait lost that call's time plus the
 * wake-up overshoot every frame and never caught up: ~59.0-59.8 fps at a 60 cap.
 *
 * Grid: deadline += period each frame. A frame more than one period late (a
 * hitch, a pause, a load) resyncs the grid instead of bursting to catch up; a
 * period change (menus, fixed-refresh pacing, scripted 30 fps) or a reset too.
 * Catch-up of a smaller lag is bounded by a floor: the wait never ends before
 * last + floor, floor = RFOM_DL_FLOOR x period. The game clock (func_001EAA40)
 * steps max(dt, min) with min lowered to the same floor (rfom_dt_min), so every
 * frame -- catch-up included -- is stepped by its real time: game time = real
 * time, as with the old limiter. Tests: project/tests/limiter_deadline_test.c. */
#ifndef RFOM_LIMITER_DEADLINE_H
#define RFOM_LIMITER_DEADLINE_H

#include <stdint.h>

#define RFOM_DL_FLOOR 0.75   /* shortest frame = 3/4 period (12.5 ms at 60): up to 4.2 ms catch-up per frame */

typedef struct { uint64_t deadline; uint64_t period; } rfom_dl_state;

/* The time the wait ends (timebase ticks). now = current time, last = previous
 * flip's stamp, period = frame period, floor = shortest frame (stamp to wait end). */
static inline uint64_t rfom_dl_wait_end(rfom_dl_state* s, uint64_t now, uint64_t last, uint64_t period, uint64_t floor)
{
    uint64_t next = s->deadline + period;
    if (!s->deadline || s->period != period || (int64_t)(now - next) > (int64_t)period || (int64_t)(last - next) > 0) {
        next = last + period;                       /* resync: the old wait, once */
        if ((int64_t)(now - next) > 0) next = now;
    }
    s->deadline = next;
    s->period = period;
    const uint64_t lo = last + floor;
    return (int64_t)(lo - next) > 0 ? lo : next;
}

static inline void rfom_dl_reset(rfom_dl_state* s) { s->deadline = 0; s->period = 0; }

#endif
