/* V7: PS3_DISPLAY_GAMMA on the CE Vulkan present (r1_pc_grade.h) against OLD rsx_d3d12_backend.c. */
#include "r1_pc_grade.h"
#include <math.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* OLD pc_set_gamma (941-950), verbatim apart from the names. */
static float old_gamma;
static void old_set_gamma(float g)
{
    if (!(g > 0.0f) || (g > 0.999f && g < 1.001f)) g = 0.0f;
    else if (g < 0.5f) g = 0.5f;
    else if (g > 2.0f) g = 2.0f;
    old_gamma = g;
}

static int file_has(const char* text, const char* needle) { return strstr(text, needle) != NULL; }

int main(int argc, char** argv)
{
    const int expect_on = argc > 1 ? atoi(argv[1]) : 1;
    /* the clamp over a sweep plus the edges and NaN / inf */
    int n = 0;
    for (int i = -400; i <= 4000; i++) {
        const float g = (float)i * 0.001f;
        old_set_gamma(g); pc_set_gamma(g);
        CHECK(memcmp((const void*)&old_gamma, (const void*)&g_pc_gamma, sizeof(float)) == 0); n++;
    }
    const float edge[] = { 0.999f, 1.001f, 0.9989f, 1.0011f, 0.49999f, 2.00001f, 1e30f, -1e30f, (float)NAN, (float)INFINITY, -(float)INFINITY, 0.0f, -0.0f };
    for (unsigned i = 0; i < sizeof edge / sizeof *edge; i++) {
        old_set_gamma(edge[i]); pc_set_gamma(edge[i]);
        CHECK(memcmp((const void*)&old_gamma, (const void*)&g_pc_gamma, sizeof(float)) == 0); n++;
    }
    /* start-up parse, as OLD blit_init: atof of PS3_DISPLAY_GAMMA when set and non-empty */
    const char* envs[] = { "0.8", "1.2", "1", "1.0005", "0.3", "3", "x", "-1", "0.9abc" };
    for (unsigned i = 0; i < sizeof envs / sizeof *envs; i++) {
        char b[64]; snprintf(b, sizeof b, "PS3_DISPLAY_GAMMA=%s", envs[i]); _putenv(b);
        g_pc_gamma = 0.0f; r1_gamma_init();
        old_set_gamma((float)atof(envs[i]));
        CHECK(g_pc_gamma == old_gamma); n++;
    }
    _putenv("PS3_DISPLAY_GAMMA="); g_pc_gamma = 0.7f; r1_gamma_init(); CHECK(g_pc_gamma == 0.7f);   /* unset: untouched */
    /* the present decision: SDR only, off at 0, RFOM_GAMMA_PASS=0 */
    pc_set_gamma(0.8f);
    CHECK(r1_gamma_for_present(0) == (expect_on ? 0.8f : 0.0f));
    CHECK(r1_gamma_for_present(1) == 0.0f);
    pc_set_gamma(1.0f);
    CHECK(r1_gamma_for_present(0) == 0.0f);
    pc_set_gamma(5.0f);
    CHECK(r1_gamma_for_present(0) == (expect_on ? 2.0f : 0.0f));
    /* the shader does OLD's s_blit_hlsl line on k.x */
    CHECK(file_has(kR1GradeHLSL, "if (k.x > 0) c = pow(saturate(c), k.x);"));
    CHECK(file_has(kR1GradeHLSL, "register(b1)") && file_has(kR1GradeHLSL, "float4 main(") && file_has(kR1GradeHLSL, "return float4(c, 1);"));
    /* the hooks in the generated rsx_vulkan_encode.inc */
    if (argc > 2) {
        FILE* fp = fopen(argv[2], "rb");
        CHECK(fp != NULL);
        if (fp) {
            fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
            char* t = (char*)malloc((size_t)sz + 1);
            size_t got = fread(t, 1, (size_t)sz, fp); t[got] = 0; fclose(fp);
            for (char *r = t, *w = t;; r++) { if (*r != '\r') *w++ = *r; if (!*r) break; }
            CHECK(file_has(t, "r1_pc_grade.h\"\nstatic VkPipeline s_r1_grade_pso;\nstatic u32 s_r1_grade_obj;\n"));
            CHECK(file_has(t, "    r1_gamma_init();\n    if (r1_gamma_pass_on())\n        s_r1_grade_pso = eng_helper_pso(eng_module(kR1GradeHLSL,"));
            CHECK(file_has(t, "const float r1_g = r1_gamma_for_present(s_hdr_on && s_present_hdr_pso);"));
            CHECK(file_has(t, "if (r1_go) { eng_helper_constants(r1_k, 8); eng_present_pass(s_r1_grade_pso, shown, r1_go); shown = r1_go; }"));
            CHECK(file_has(t, "if (s_r1_grade_pso) vkDestroyPipeline(s_dev, s_r1_grade_pso, NULL);"));
            /* order: FXAA, the HDR / area pass, gamma, then the blit from `shown` */
            const char* fx = strstr(t, "eng_present_pass(s_fxaa_pso, shown, aa)");
            const char* ar = strstr(t, "eng_present_pass(s_area_pso, shown, ar2)");
            const char* gm = strstr(t, "eng_present_pass(s_r1_grade_pso, shown, r1_go)");
            const char* sh = strstr(t, "if (shown != present_surface) src = eng_obj(shown);");
            const char* bl = strstr(t, "vkCmdBlitImage(s_cmd, src->img");
            CHECK(fx && ar && gm && sh && bl && fx < ar && ar < gm && gm < sh && sh < bl);
            const char* ini = strstr(t, "r1_gamma_init();");
            const char* sc = strstr(t, "eng_swapchain_create() != 0) { fprintf(stderr, \"[RSX vulkan] swap chain creation failed");
            CHECK(ini && sc && ini < sc);
            free(t);
        }
    }
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_pc_grade: %d OLD gamma cases match, expect_on=%d\n", n, expect_on);
    return 0;
}
