#pragma once
/* Shared 30 Hz tick for gameplay code that assumes 30 fps (docs/SETTINGS.md RFOM_HIFPS30). */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int   rfom_hf_on(int which);          /* master RFOM_HIFPS30 (default 1) && per-fix switch */
int   rfom_hf_tick(void);             /* 1 = this game frame crosses a 1/30 s boundary */
float rfom_hf_step(void);             /* this frame's game step (s) */
void  rfom_hf_leap_rec(uint64_t obj);
float rfom_hf_leap_left(uint64_t obj, float left);
enum { RFOM_HF_LEAP = 0, RFOM_HF_TIMER, RFOM_HF_MARKS, RFOM_HF_FIRE, RFOM_HF_COUNT };
#ifdef __cplusplus
}
#endif
