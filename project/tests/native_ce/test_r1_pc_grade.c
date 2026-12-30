/* V7 / V8: PS3_DISPLAY_GAMMA and the colour-blind filter on the CE Vulkan present (r1_pc_grade.h)
 * against OLD rsx_d3d12_backend.c. */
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

/* OLD s_blit_hlsl cvd() 2322-2334, verbatim. */
static const char old_cvd[] =
    "float3 s2l(float3 c) { c = saturate(c); return lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c)); }\n"
    "float3 l2s(float3 c) { c = saturate(c); return lerp(c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c)); }\n"
    "float3 cvd(float3 g, float m) {\n"
    "  float3 c = s2l(g);\n"
    "  float3 l = float3(dot(c, float3(17.8824, 43.5161, 4.11935)), dot(c, float3(3.45565, 27.1554, 3.86714)),\n"
    "                    dot(c, float3(0.0299566, 0.184309, 1.46709)));\n"
    "  if (m < 1.5) l.x = 2.02344 * l.y - 2.52581 * l.z; else if (m < 2.5) l.y = 0.494207 * l.x + 1.24827 * l.z;\n"
    "  else l.z = -0.395913 * l.x + 0.801109 * l.y;\n"
    "  float3 s = float3(dot(l, float3(0.0809444479, -0.130504409, 0.116721066)),\n"
    "                    dot(l, float3(-0.0102485335, 0.0540193266, -0.113614708)),\n"
    "                    dot(l, float3(-0.000365296938, -0.00412161469, 0.693511405)));\n"
    "  float3 e = c - s; return l2s(c + float3(0, 0.7 * e.r + e.g, 0.7 * e.r + e.b)); }\n";
/* OLD: k2.y = (float)g_pc_cvd_mode; applied when > 0.5; cvd's branch: < 1.5 protan, < 2.5 deutan, else tritan. */
static int old_cvd_branch(int mode)
{
    const float m = (float)mode;
    if (!(m > 0.5f)) return 0;
    return m < 1.5f ? 1 : m < 2.5f ? 2 : 3;
}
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
    /* V8: the mode OLD's float tests pick, and where the pass runs */
    for (int m = -5; m <= 12; m++) {
        g_pc_cvd_mode = m;
        CHECK(r1_cvd_for_present() == (expect_on ? old_cvd_branch(m) : 0)); n++;
    }
    {
        float g; int cv;
        g_pc_cvd_mode = 2; pc_set_gamma(0.8f);
        CHECK(r1_grade_plan(0, &g, &cv) == (expect_on ? 2 : 0) && g == (expect_on ? 0.8f : 0.0f) && cv == (expect_on ? 2 : 0));
        CHECK(r1_grade_plan(1, &g, &cv) == (expect_on ? 1 : 0) && g == 0.0f && cv == (expect_on ? 2 : 0));
        g_pc_cvd_mode = 0;
        CHECK(r1_grade_plan(0, &g, &cv) == (expect_on ? 2 : 0) && cv == 0);
        CHECK(r1_grade_plan(1, &g, &cv) == 0);
        pc_set_gamma(1.0f);
        CHECK(r1_grade_plan(0, &g, &cv) == 0);
        g_pc_cvd_mode = 3;
        CHECK(r1_grade_plan(0, &g, &cv) == (expect_on ? 2 : 0) && g == 0.0f);
        g_pc_cvd_mode = 0;
    }
    CHECK(file_has(kR1GradeHLSL, old_cvd));
    {
        char b[sizeof kR1GradeHLSL + 32];
        CHECK(r1_grade_hlsl(3, b, sizeof b) && !strncmp(b, "#define R1_CVD 3\n", 17) && !strcmp(b + 17, kR1GradeHLSL));
        CHECK(!r1_grade_hlsl(1, b, 40));
    }
    CHECK(file_has(kR1GradeHLSL, "  if (k.x > 0) c = pow(saturate(c), k.x);\n  if (R1_CVD > 0) c = cvd(c, R1_CVD);\n"));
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
            CHECK(file_has(t, "r1_pc_grade.h\"\nstatic VkPipeline s_r1_grade_pso[4];\nstatic u32 s_r1_grade_obj, s_r1_cvd_obj;\n"));
            CHECK(file_has(t, "if ((r1_m ? r1_cvd_pass_on() : r1_gamma_pass_on()) && r1_grade_hlsl(r1_m, r1_t, sizeof r1_t))\n"
                              "            s_r1_grade_pso[r1_m] = eng_helper_pso(eng_module(r1_t,"));
            CHECK(file_has(t, "const int r1_plan = r1_grade_plan(s_hdr_on && s_present_hdr_pso, &r1_g, &r1_cv);"));
            CHECK(file_has(t, "if (r1_plan == 1 && s_r1_grade_pso[r1_cv]) {"));
            CHECK(file_has(t, "if (r1_co) { eng_present_pass(s_r1_grade_pso[r1_cv], shown, r1_co); shown = r1_co; }"));
            CHECK(file_has(t, "if (r1_plan == 2 && s_r1_grade_pso[r1_cv] && r1_gs) {"));
            CHECK(file_has(t, "if (r1_go) { eng_helper_constants(r1_k, 8); eng_present_pass(s_r1_grade_pso[r1_cv], shown, r1_go); shown = r1_go; }"));
            CHECK(file_has(t, "if (s_r1_grade_pso[r1_m]) vkDestroyPipeline(s_dev, s_r1_grade_pso[r1_m], NULL);"));
            /* HDR: colour-blind before the HDR pass reads `shown` */
            const char* pc = strstr(t, "eng_present_pass(s_r1_grade_pso[r1_cv], shown, r1_co)");
            const char* hd = strstr(t, "eng_present_pass(s_present_hdr_pso, shown, ho)");
            CHECK(pc && hd && pc < hd);
            /* order: FXAA, the HDR / area pass, gamma, then the blit from `shown` */
            const char* fx = strstr(t, "eng_present_pass(s_fxaa_pso, shown, aa)");
            const char* ar = strstr(t, "eng_present_pass(s_area_pso, shown, ar2)");
            const char* gm = strstr(t, "eng_present_pass(s_r1_grade_pso[r1_cv], shown, r1_go)");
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
    printf("r1_pc_grade: %d OLD gamma / colour-blind cases match, expect_on=%d\n", n, expect_on);
    return 0;
}
