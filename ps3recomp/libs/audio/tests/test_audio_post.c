/* tests/test_audio_post.c - audio_post.h: fade ramp and high-frequency cut.
 * Build: clang-cl /nologo test_audio_post.c  (exit 0 = ALL PASSED) */
#include <stdio.h>
#include <math.h>
#include "../audio_post.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* steady-state gain of the low-pass at hz (stereo, same tone on both sides) */
static float lp_gain(float cutoff, float hz)
{
    AudioHfCut f; audio_hfcut_init(&f, cutoff, 48000.0f);
    static float b[256 * 2];
    float pk = 0.0f;
    for (int blk = 0, t = 0; blk < 200; blk++) {
        for (int i = 0; i < 256; i++, t++) b[i * 2] = b[i * 2 + 1] = sinf(2.0f * 3.14159265f * hz * (float)t / 48000.0f);
        audio_hfcut_block(&f, b, 256, 2);
        if (blk >= 150) for (int i = 0; i < 512; i++) if (fabsf(b[i]) > pk) pk = fabsf(b[i]);
    }
    return pk;
}

int main(void)
{
    /* low-pass: passband untouched, -3 dB at cutoff, strong cut an octave+ above */
    const float g100 = lp_gain(5000.0f, 100.0f), gc = lp_gain(5000.0f, 5000.0f), g15k = lp_gain(5000.0f, 15000.0f);
    printf("5 kHz cut: 100 Hz %.3f, 5 kHz %.3f, 15 kHz %.3f\n", g100, gc, g15k);
    CHECK(g100 > 0.99f && g100 < 1.01f, "100 Hz gain %.3f", g100);
    CHECK(gc > 0.66f && gc < 0.75f, "cutoff gain %.3f (want ~0.707)", gc);
    CHECK(g15k < 0.15f, "15 kHz gain %.3f", g15k);
    { AudioHfCut f; audio_hfcut_init(&f, 0.0f, 48000.0f); CHECK(!f.on, "0 Hz must be off");
      float b[4] = { 0.5f, -0.5f, 0.25f, 1.0f }; audio_hfcut_block(&f, b, 2, 2);
      CHECK(b[0] == 0.5f && b[3] == 1.0f, "off must not change samples"); }

    /* fade: down to 0 in AUDIO_FADE_SAMPLES, monotonic, then reports silent; back up the same way */
    { static float b[256 * 2]; float g = 1.0f, last = 1.0f; int silent = 0, blocks = 0, mono = 1;
      while (!silent && blocks < 100) {
          for (int i = 0; i < 512; i++) b[i] = 1.0f;
          silent = audio_fade_block(b, 256, 2, &g, 1);
          for (int i = 0; i < 256; i++) { if (b[i * 2] > last + 1e-6f) mono = 0; last = b[i * 2]; }
          blocks++;
      }
      CHECK(silent && g == 0.0f, "fade out never finished");
      CHECK(blocks == (int)((AUDIO_FADE_SAMPLES + 255) / 256), "fade out took %d blocks", blocks);
      CHECK(mono, "fade out not monotonic");
      for (int i = 0; i < 512; i++) b[i] = 1.0f;
      CHECK(audio_fade_block(b, 256, 2, &g, 1) == 1 && b[0] == 0.0f && b[511] == 0.0f, "muted block not silent");
      for (int i = 0; i < 512; i++) b[i] = 1.0f;
      CHECK(audio_fade_block(b, 256, 2, &g, 0) == 0, "unmuted reports silent");
      CHECK(b[0] > 0.0f && b[0] < 0.01f && b[510] > b[0], "fade in does not start from ~0 and rise (%f %f)", b[0], b[510]);
      for (int k = 0; k < 40; k++) { for (int i = 0; i < 512; i++) b[i] = 1.0f; audio_fade_block(b, 256, 2, &g, 0); }
      CHECK(g == 1.0f && b[0] == 1.0f, "fade in did not reach 1"); }

    printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
