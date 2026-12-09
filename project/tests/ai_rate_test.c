/* rfom_ai_rate.h: the AI round-robin (frame % P == phase) keeps the PS3's
 * 30 Hz cadence. <= 30 fps: identical to the game's frame % P every frame.
 * 60 fps: every phase still fires, once per P ticks (16/30 s), not twice. */
#include <stdio.h>
#include "../rfom_ai_rate.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

#define TB 79800000.0
/* the clock's clamped per-frame timebase step for a frame time (s), max 1/30 as in gameplay */
static uint64_t step(double s) { if (s > 1.0 / 30.0) s = 1.0 / 30.0; return (uint64_t)((float)s * (float)TB); }

/* run `frames` clock frames of the given times; count phase hits for P = 16 */
static void run(double (*ft)(int), int frames, uint32_t frame0, int exact, int hits[16], int* mism)
{
    rfom_ai_rr_state s = {0};
    uint32_t f = frame0; uint64_t t = 123456789ull;
    *mism = 0;
    for (int i = 0; i < frames; i++) {
        f++; t += step(ft(i));
        const uint64_t orig = f % 16;
        const uint64_t r = rfom_ai_rr_eval(&s, f, t, 16, orig);
        CHECK(rfom_ai_rr_eval(&s, f, t, 16, orig) == r);   /* same frame, same answer (many agents) */
        if (exact && r != orig) (*mism)++;
        if (r != RFOM_AI_NONE) { CHECK(r < 16); hits[r]++; }
    }
}
static double f30(int i) { (void)i; return 1.0 / 30.0; }
static double f30j(int i) { return i & 1 ? 1.0 / 29.0 : 1.0 / 31.5; }   /* jittery capped 30: clamp gives 1/30 or 1/31.5 */
static double f20(int i) { (void)i; return 1.0 / 20.0; }
static double f60(int i) { (void)i; return 1.0 / 60.0; }
static double f45(int i) { (void)i; return 1.0 / 45.0; }
static double f144(int i) { (void)i; return 1.0 / 144.0; }

int main(void)
{
    int h[16] = {0}, m;
    /* <= 30 fps: identical every frame, also across the u32 frame wrap */
    run(f30, 3000, 0, 1, h, &m);           CHECK(m == 0);
    run(f30, 64, 0xFFFFFFE0u, 1, h, &m);   CHECK(m == 0);
    run(f20, 3000, 77, 1, h, &m);          CHECK(m == 0);
    { int hh[16] = {0}; run(f30j, 3000, 5, 0, hh, &m);
      /* a 1/31.5 s frame (0.95 x step) can fall between ticks; still ~30 ticks/s */
      int tot = 0; for (int k = 0; k < 16; k++) tot += hh[k]; CHECK(tot > 2900); }

    /* 60 fps: 60 s = 3600 frames = 1800 ticks; each phase 1800/16 = 112-113 times, not 225 */
    { int hh[16] = {0}; run(f60, 3600, 10, 0, hh, &m);
      for (int k = 0; k < 16; k++) CHECK(hh[k] >= 112 && hh[k] <= 113); }
    /* 45 fps: 2700 frames = 1800 ticks */
    { int hh[16] = {0}; run(f45, 2700, 10, 0, hh, &m);
      for (int k = 0; k < 16; k++) CHECK(hh[k] >= 111 && hh[k] <= 114); }
    /* 144 fps */
    { int hh[16] = {0}; run(f144, 8640, 10, 0, hh, &m);
      for (int k = 0; k < 16; k++) CHECK(hh[k] >= 111 && hh[k] <= 114); }

    /* 60 fps: consecutive hits of one phase are exactly 32 frames (16/30 s) apart */
    { rfom_ai_rr_state s = {0}; uint32_t f = 0; uint64_t t = 0; int last = -1, ok = 1, n = 0;
      for (int i = 0; i < 2000; i++) { f++; t += step(1.0 / 60.0);
        if (rfom_ai_rr_eval(&s, f, t, 16, f % 16) == 7) { if (last >= 0 && i - last != 32) ok = 0; last = i; n++; } }
      CHECK(ok && n >= 60); }

    /* paused (frame and ticks frozen): the answer does not change */
    { rfom_ai_rr_state s = {0}; const uint64_t a = rfom_ai_rr_eval(&s, 100, 5000, 16, 4);
      for (int i = 0; i < 10; i++) CHECK(rfom_ai_rr_eval(&s, 100, 5000, 16, 4) == a); CHECK(a == 4); }
    /* period 0 (the game divides to 0): untouched */
    { rfom_ai_rr_state s = {0}; CHECK(rfom_ai_rr_eval(&s, 100, 5000, 0, 99) == 99); }
    /* frames skipped between AI calls at 30 fps: still exact */
    { rfom_ai_rr_state s = {0}; uint32_t f = 50; uint64_t t = 0; int bad = 0;
      for (int i = 0; i < 300; i++) { const int n = 1 + i % 5; f += n; t += n * step(1.0 / 30.0);
        if (rfom_ai_rr_eval(&s, f, t, 16, f % 16) != f % 16) bad++; }
      CHECK(bad == 0); }
    /* level reload: the clock restarts (ticks go back) -> resync to the frame */
    { rfom_ai_rr_state s = {0}; rfom_ai_rr_eval(&s, 1000, 900000000ull, 16, 1000 % 16);
      CHECK(rfom_ai_rr_eval(&s, 3, 1000, 16, 3) == 3); }

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("ai_rate_test: all passed\n");
    return 0;
}
