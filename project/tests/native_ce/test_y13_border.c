/* Y13: Vulkan samplers honour SET_TEXTURE_BORDER_COLOR like OLD R1's D3D12
 * guest samplers (RSX_BORDER_COLOR, rsx_border_rgba). argv[1] = the CE draw
 * engine (eng_border_class is pinned), argv[2] = the generated Vulkan engine
 * (the hook must be in eng_sampler_slot). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan_core.h>
#include "r1_border.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)

static char* slurp(const char* p)
{
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) {   /* CRLF-agnostic pins */
        size_t k = 0;
        for (long i = 0; i < n; i++) if (b[i] != '\r') b[k++] = b[i];
        b[k] = 0;
    }
    fclose(f);
    return b;
}

/* CE rsx_draw_engine.c eng_border_class with PS3RECOMP_ENG_BORDER on (pinned below). */
static unsigned ce_class(unsigned format, unsigned border)
{
    const unsigned base = format & 0x9Fu;
    if (base >= 0x90u && base <= 0x93u) return (border & 0x00FFFFFFu) == 0x00FFFFFFu ? 2u : 0u;
    if (border == 0x00000000u) return 0u;
    if (border == 0xFF000000u) return 1u;
    if (border == 0xFFFFFFFFu) return 2u;
    return 3u;
}

/* OLD rsx_ext_state.h rsx_border_rgba: ARGB -> R,G,B,A */
static void old_rgba(unsigned c, float o[4])
{
    o[0] = (float)((c >> 16) & 0xFFu) / 255.0f;
    o[1] = (float)((c >> 8) & 0xFFu) / 255.0f;
    o[2] = (float)(c & 0xFFu) / 255.0f;
    o[3] = (float)(c >> 24) / 255.0f;
}

static void vk_rgba(VkBorderColor b, float o[4])
{
    const float v = b == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE ? 1.0f : 0.0f;
    o[0] = o[1] = o[2] = v;
    o[3] = b == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK ? 0.0f : 1.0f;
}

int main(int argc, char** argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s <rsx_draw_engine.c> <generated rsx_vulkan_engine.c>\n", argv[0]); return 2; }
    char* de = slurp(argv[1]);
    char* ve = slurp(argv[2]);
    CHECK(de && ve, "cannot read sources");
    if (de) {
        static const char* pin[] = {
            "if (base >= 0x90u && base <= 0x93u)            /* DEPTH24_D8(_FLOAT), DEPTH16(_FLOAT) */\n"
            "        return (border & 0x00FFFFFFu) == 0x00FFFFFFu ? 2u : 0u;",
            "if (border == 0x00000000u) return 0u;\n    if (border == 0xFF000000u) return 1u;\n"
            "    if (border == 0xFFFFFFFFu) return 2u;\n    return 3u;",
            "n->samp.border = eng_border_class(t->format, t->border_color);",
        };
        for (size_t i = 0; i < sizeof pin / sizeof *pin; i++)
            CHECK(strstr(de, pin[i]), "draw engine changed: %.60s", pin[i]);
    }
    if (ve) {
        const char* slot = strstr(ve, "static int eng_sampler_slot(");
        const char* end = slot ? strstr(slot, "return (int)s_samp_count++;") : NULL;
        CHECK(slot && end, "eng_sampler_slot not found");
        if (slot && end) {
            const char* key = strstr(slot, "r1_border_class(d->border, r1_border_on()) << 61");
            const char* app = strstr(slot, "si.borderColor = r1_border_apply(");
            const char* mk = strstr(slot, "vkCreateSampler(");
            CHECK(key && key < end, "border class not in the sampler cache key");
            CHECK(app && mk && app < mk, "border not applied before vkCreateSampler");
            CHECK(!strstr(slot, "si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;") ||
                  strstr(slot, "si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;") > end,
                  "old fixed border still set");
        }
    }

    /* Every colour OLD's D3D12 sampler returned exactly, now on Vulkan. */
    static const struct { unsigned fmt, c; } ex[] = {
        { 0x85, 0x00000000u }, { 0x85, 0xFF000000u }, { 0x85, 0xFFFFFFFFu },
        { 0x81, 0xFFFFFFFFu }, { 0xA8, 0xFF000000u }, { 0x86, 0x00000000u },
    };
    for (size_t i = 0; i < sizeof ex / sizeof *ex; i++) {
        VkSamplerAddressMode u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, v = u, w = u;
        const unsigned cls = r1_border_class(ce_class(ex[i].fmt, ex[i].c), 1);
        float a[4], b[4];
        old_rgba(ex[i].c, a);
        vk_rgba(r1_border_apply(cls, &u, &v, &w), b);
        CHECK(!memcmp(a, b, sizeof a), "fmt %02X border %08X: OLD %g,%g,%g,%g Vulkan %g,%g,%g,%g",
              ex[i].fmt, ex[i].c, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
        CHECK(u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER && v == u && w == u, "exact class lost BORDER");
    }
    /* Depth maps: 24-bit 1.0 border compares as far (white R), 0 as near. */
    {
        VkSamplerAddressMode u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, v = u, w = u;
        float b[4];
        vk_rgba(r1_border_apply(r1_border_class(ce_class(0x81 | 0x10, 0x00FFFFFFu), 1), &u, &v, &w), b);
        CHECK(b[0] == 1.0f, "DEPTH24 1.0 border not 1.0");
        vk_rgba(r1_border_apply(r1_border_class(ce_class(0x92, 0xFF000000u), 1), &u, &v, &w), b);
        CHECK(b[0] == 0.0f, "DEPTH16 0 border not 0");
    }
    /* Class 3 (no core colour): BORDER axes clamp to the edge, others keep their mode. */
    {
        VkSamplerAddressMode u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, v = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                             w = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        (void)r1_border_apply(r1_border_class(ce_class(0x85, 0x80808080u), 1), &u, &v, &w);
        CHECK(u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE && v == VK_SAMPLER_ADDRESS_MODE_REPEAT &&
              w == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, "class 3 axes");
    }
    /* Off: the old transparent black, BORDER kept, one cache key. */
    {
        VkSamplerAddressMode u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, v = u, w = u;
        for (unsigned c = 0; c < 4; c++) {
            CHECK(r1_border_class(c, 0) == 0u, "off class");
            CHECK(r1_border_apply(r1_border_class(c, 0), &u, &v, &w) == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, "off colour");
        }
        CHECK(u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, "off changed mode");
    }
    free(de); free(ve);
    if (fails) { fprintf(stderr, "y13: %d FAILED\n", fails); return 1; }
    printf("y13: Vulkan border colours match OLD for every exact class; class 3 edge clamp; off = old\n");
    return 0;
}
