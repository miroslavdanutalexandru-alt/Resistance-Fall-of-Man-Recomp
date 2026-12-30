/* V12: RSX_LOD_BIAS / PORT_UPSCALE_LOD_BIAS on the CE Vulkan samplers, exact against OLD R1.
 * argv[1] = expected global bias (the ctest environment), argv[2] = the generated Vulkan engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "port_dlss_quality.h"   /* OLD: pdq_lod_parse / pdq_lod_bias, verbatim */
#include "r1_lod_bias.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)

static int ieq(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

/* OLD rsx_d3d12_backend.c 4505-4546 with RSX_FSR unset (CE R1 has no upscaler) */
static float old_bias(const char* pul, const char* e)
{
    float lod_bias;
    const pdq_lod_cfg pcfg = pdq_lod_parse(pul);
    if (pcfg.mode != PDQ_LOD_UNSET) lod_bias = pdq_lod_bias(&pcfg, 1.0f, -2.0f, 2.0f);
    else if (e && *e && !ieq(e, "auto")) lod_bias = (float)atof(e);
    else lod_bias = 0.0f;   /* f unset: (f && ...) ? log2f(up) : 0; the display reference only acts when < 0 */
    if (lod_bias < -2.0f) lod_bias = -2.0f;
    if (lod_bias > 2.0f) lod_bias = 2.0f;
    return lod_bias;
}

static char* slurp(const char* p)
{
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) { size_t k = 0; for (long i = 0; i < n; i++) if (b[i] != '\r') b[k++] = b[i]; b[k] = 0; }
    fclose(f);
    return b;
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: expected engine.c\n"); return 2; }
    static const char* vals[] = { NULL, "", " ", "0", "-0.5", "-1", "-2", "-2.5", "-7", "1", "2", "3.25", "0.125",
        "auto", "AUTO", "Auto", "off", "OFF", "nv", "NV", "auto-1", "output", "output-1", "abc", "-0.5x",
        "-0.5 ", " -1", "1e0", "-.75", "+1", "0x1", "inf", "-inf" };
    const int nv = (int)(sizeof vals / sizeof vals[0]);
    int n = 0;
    for (int i = 0; i < nv; i++)
        for (int j = 0; j < nv; j++) {
            const float o = old_bias(vals[i], vals[j]), c = r1_lod_bias_parse(vals[i], vals[j]);
            CHECK(memcmp(&o, &c, sizeof o) == 0 || (o == 0.0f && c == 0.0f), "parse PUL=%s RLB=%s old %g ce %g",
                  vals[i] ? vals[i] : "(null)", vals[j] ? vals[j] : "(null)", o, c);
            n++;
        }
    CHECK(r1_lod_bias_parse("-1", "1") == -1.0f && r1_lod_bias_parse("abc", "1") == 1.0f &&
          r1_lod_bias_parse(NULL, "-0.5") == -0.5f && r1_lod_bias_parse("nv", "-1") == 0.0f &&
          r1_lod_bias_parse(NULL, NULL) == 0.0f && r1_lod_bias_parse(NULL, "-9") == -2.0f, "parse anchors");

    /* the process global follows the ctest environment */
    CHECK(r1_lod_bias_global() == (float)atof(argv[1]), "global %g expected %s", r1_lod_bias_global(), argv[1]);

    /* total: sum, device clamp, 1/256 grid; key bits: 0 -> 0 and one-to-one over the grid */
    CHECK(r1_lod_bias_total(0.0f, 0.0f, 15.0f) == 0.0f && r1_lod_bias_keybits(0.0f) == 0ull, "zero");
    CHECK(r1_lod_bias_total(-2.10546875f, -0.5f, 15.0f) == -2.60546875f, "sum");
    CHECK(r1_lod_bias_total(-1.0f, -2.0f, 2.0f) == -2.0f && r1_lod_bias_total(3.0f, 0.0f, 2.0f) == 2.0f, "limit");
    CHECK(r1_lod_bias_total(-16.0f, 0.0f, 15.99f) == -2047.0f / 256.0f, "key field clamp");
    CHECK(r1_lod_bias_total(0.3f, 0.0f, 15.0f) == 77.0f / 256.0f && r1_lod_bias_total(-0.3f, 0.0f, 15.0f) == -77.0f / 256.0f, "grid");
    CHECK(r1_lod_bias_total(NAN, 0.0f, 15.0f) == 0.0f, "nan");
    {
        static unsigned char seen[4096];
        for (int q = -2047; q <= 2047; q++) {
            const unsigned long long k = r1_lod_bias_keybits((float)q / 256.0f);
            CHECK((k & ~(0xFFFull << 44)) == 0, "keybits range %d", q);
            const unsigned s = (unsigned)(k >> 44);
            CHECK(!seen[s], "keybits collision %d", q);
            seen[s] = 1;
        }
    }

    /* pins: the hook is in eng_sampler_slot, bias in both the key and the sampler */
    char* src = slurp(argv[2]);
    CHECK(src != NULL, "read %s", argv[2]);
    if (src) {
        const char* fn = strstr(src, "static int eng_sampler_slot(const rsx_be_sampler_desc* d, int aniso_ok)\n{");
        const char* inc = strstr(src, "r1_lod_bias.h\"");
        CHECK(fn && inc && inc < fn, "include before eng_sampler_slot");
        const char* end = fn ? strstr(fn, "\n}\n") : NULL;
        const char* key = fn ? strstr(fn, "const u64 key = ") : NULL;
        const char* lb = fn ? strstr(fn, "const float r1lb = r1_lod_bias_total(d->lod_bias, r1_lod_bias_global(), s_props.limits.maxSamplerLodBias);") : NULL;
        const char* kl = fn ? strstr(fn, "const u64 key_lb = key | r1_lod_bias_keybits(r1lb);") : NULL;
        const char* look = fn ? strstr(fn, "if (s_samp[i].key == key_lb) return (int)i;") : NULL;
        const char* minl = fn ? strstr(fn, "si.minLod = d->min_lod;") : NULL;
        const char* mb = fn ? strstr(fn, "si.mipLodBias = r1lb;") : NULL;
        const char* cr = fn ? strstr(fn, "vkCreateSampler(") : NULL;
        const char* st = fn ? strstr(fn, "s_samp[s_samp_count].key = key_lb;") : NULL;
        CHECK(end && key && lb && kl && look && minl && mb && cr && st, "hook pieces present");
        if (end && key && lb && kl && look && minl && mb && cr && st) {
            CHECK(key < lb && lb < kl && kl < look && look < minl && minl < mb && mb < cr && cr < st && st < end, "hook order");
            CHECK(!strstr(fn, "s_samp[i].key == key)") || strstr(fn, "s_samp[i].key == key)") > end, "old lookup gone");
            CHECK(!strstr(src, "s_samp[s_samp_count].key = key;"), "old store gone");
        }
        free(src);
    }
    CHECK(n > 1000, "compared %d", n);
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_lod_bias ok (%d OLD parses, global %g)\n", n, r1_lod_bias_global());
    return 0;
}
