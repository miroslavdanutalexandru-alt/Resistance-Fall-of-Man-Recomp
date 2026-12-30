/* V6-V9: RSX_SHARPEN, PS3_DISPLAY_GAMMA, the colour-blind filter and RFOM_LUT on the CE Vulkan present (r1_pc_grade.h)
 * against OLD rsx_d3d12_backend.c. */
#include "r1_pc_grade.h"
#include <math.h>
#include <direct.h>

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
/* OLD lut_parse (2419-2454) and lut_init's table half (2455-2467), verbatim apart from the names. */
static int old_lut_parse(const char* path, float* out /* 4096*4 */)
{
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char ln[256]; int n = 0, got = 0, cap = 0; float* src = NULL;
    while (fgets(ln, sizeof ln, f)) {
        const char* p = ln; while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || *p == '\n' || *p == '\r') continue;
        if (!strncmp(p, "LUT_3D_SIZE", 11)) { n = atoi(p + 11); if (n < 2 || n > 64) break;
                                              cap = n * n * n; src = (float*)malloc(sizeof(float) * 3 * (size_t)cap); continue; }
        if ((*p >= 'A' && *p <= 'Z')) continue;   /* TITLE, DOMAIN_MIN/MAX, LUT_1D_SIZE (1D not supported: n stays 0) */
        if (!src) continue;
        float r, g, b;
        if (sscanf(p, "%f %f %f", &r, &g, &b) == 3 && got < cap) { src[3 * got] = r; src[3 * got + 1] = g; src[3 * got + 2] = b; got++; }
    }
    fclose(f);
    if (!src || got != cap) { free(src); return 0; }
    for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        const float q[3] = { x / 15.0f * (n - 1), y / 15.0f * (n - 1), z / 15.0f * (n - 1) };
        int i0[3], i1[3]; float t[3];
        for (int a = 0; a < 3; a++) { i0[a] = (int)q[a]; if (i0[a] > n - 2) i0[a] = n - 2; i1[a] = i0[a] + 1; t[a] = q[a] - (float)i0[a]; }
        float* o = out + 4 * (z * 256 + y * 16 + x);
        for (int ch = 0; ch < 3; ch++) {
            float v = 0.0f;
            for (int k = 0; k < 8; k++) {   /* .cube order: red fastest, then green, then blue */
                const int xi = (k & 1) ? i1[0] : i0[0], yi = (k & 2) ? i1[1] : i0[1], zi = (k & 4) ? i1[2] : i0[2];
                const float w = ((k & 1) ? t[0] : 1 - t[0]) * ((k & 2) ? t[1] : 1 - t[1]) * ((k & 4) ? t[2] : 1 - t[2]);
                v += w * src[3 * ((zi * n + yi) * n + xi) + ch];
            }
            o[ch] = v;
        }
        o[3] = 1.0f;
    }
    free(src);
    return 1;
}
static int old_lut_init(float* tab)
{
    const char* e = getenv("RFOM_LUT");
    if (!e || !*e || !strcmp(e, "0") || !_stricmp(e, "off")) return 0;
    char path[260]; snprintf(path, sizeof path, "luts\\%s%s", e, strchr(e, '.') ? "" : ".cube");
    if (!old_lut_parse(path, tab)) return 0;
    float mix = 1.0f;
    { const char* m = getenv("RFOM_LUT_MIX"); if (m && *m) { mix = (float)atof(m) / 100.0f; if (mix < 0) mix = 0; if (mix > 1) mix = 1; } }
    for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        float* o = tab + 4 * (z * 256 + y * 16 + x);
        o[0] = x / 15.0f + (o[0] - x / 15.0f) * mix; o[1] = y / 15.0f + (o[1] - y / 15.0f) * mix; o[2] = z / 15.0f + (o[2] - z / 15.0f) * mix;
    }
    return 1;
}
/* OLD PC_LUT block (2304-2313): only lutf's fetch differs in CE (a texture at t1, not a cbuffer). */
static const char old_grade[] =
    "float3 grade(float3 c) { float3 p = saturate(c) * 15.0; int3 i = min(int3(p), 14); float3 f = p - float3(i);\n"
    "  float3 a = lerp(lerp(lutf(i), lutf(i + int3(1, 0, 0)), f.x), lerp(lutf(i + int3(0, 1, 0)), lutf(i + int3(1, 1, 0)), f.x), f.y);\n"
    "  float3 b = lerp(lerp(lutf(i + int3(0, 0, 1)), lutf(i + int3(1, 0, 1)), f.x), lerp(lutf(i + int3(0, 1, 1)), lutf(i + int3(1, 1, 1)), f.x), f.y);\n"
    "  return lerp(a, b, f.z); }\n";
/* a .cube of size n (kind 0 identity, 1 a fixed pseudo-random grade), with the header lines OLD skips */
static void write_cube(const char* path, int n, int kind, const char* size_line, int drop)
{
    FILE* f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# test LUT\nTITLE \"t\"\n%s\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n\n", size_line);
    unsigned s = 12345u + (unsigned)n;
    const int total = n * n * n - drop;
    for (int i = 0; i < total; i++) {
        const int x = i % n, y = i / n % n, z = i / (n * n);
        float v[3] = { x / (float)(n - 1), y / (float)(n - 1), z / (float)(n - 1) };
        if (kind) for (int c = 0; c < 3; c++) { s = s * 1103515245u + 12345u; v[c] = (float)((s >> 8) & 0xFFFF) / 65535.0f; }
        fprintf(f, "%s%.6f %.6f %.6f\n", i % 7 ? "" : "\t ", v[0], v[1], v[2]);
    }
    fclose(f);
}
/* OLD blit_init 2493-2494, verbatim */
static float old_sharpen(void)
{
    float s_blit_sharpen;
    { const char* e = getenv("RSX_SHARPEN"); s_blit_sharpen = e ? (float)atof(e) : 0.0f;
      if (s_blit_sharpen < 0.0f) s_blit_sharpen = 0.0f; if (s_blit_sharpen > 2.0f) s_blit_sharpen = 2.0f; }
    return s_blit_sharpen;
}
/* bilinear, clamp-to-edge, D3D/Vulkan texel centres: one channel of a w x h image at uv */
static double bil(const double* im, int w, int h, double u, double v)
{
    const double x = u * w - 0.5, y = v * h - 0.5;
    const int x0 = (int)floor(x), y0 = (int)floor(y); const double fx = x - x0, fy = y - y0;
    #define T(X, Y) im[(((Y) < 0 ? 0 : (Y) >= h ? h - 1 : (Y)) * w) + ((X) < 0 ? 0 : (X) >= w ? w - 1 : (X))]
    const double r = (T(x0, y0) * (1 - fx) + T(x0 + 1, y0) * fx) * (1 - fy) + (T(x0, y0 + 1) * (1 - fx) + T(x0 + 1, y0 + 1) * fx) * fy;
    #undef T
    return r;
}
static double sat(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
/* where CE's lutf reads texel (y*16 + x, z) of the 256-wide texture, as uploaded row-major */
static const float* tex_lutf(const float* tab, int x, int y, int z) { return tab + 4 * (z * 256 + (y * 16 + x)); }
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
        CHECK(r1_grade_plan(0, 0, &g, &cv) == (expect_on ? 2 : 0) && g == (expect_on ? 0.8f : 0.0f) && cv == (expect_on ? 2 : 0));
        CHECK(r1_grade_plan(1, 0, &g, &cv) == (expect_on ? 1 : 0) && g == 0.0f && cv == (expect_on ? 2 : 0));
        g_pc_cvd_mode = 0;
        CHECK(r1_grade_plan(0, 0, &g, &cv) == (expect_on ? 2 : 0) && cv == 0);
        CHECK(r1_grade_plan(1, 0, &g, &cv) == 0);
        pc_set_gamma(1.0f);
        CHECK(r1_grade_plan(0, 0, &g, &cv) == 0);
        g_pc_cvd_mode = 3;
        CHECK(r1_grade_plan(0, 0, &g, &cv) == (expect_on ? 2 : 0) && g == 0.0f);
        g_pc_cvd_mode = 0;
        /* V9: a loaded LUT grades on its own, in SDR and before the HDR pass (OLD: both shaders) */
        CHECK(r1_grade_plan(0, 1, &g, &cv) == 2 && g == 0.0f && cv == 0);
        CHECK(r1_grade_plan(1, 1, &g, &cv) == 1 && g == 0.0f && cv == 0);
        pc_set_gamma(0.8f); g_pc_cvd_mode = 1;
        CHECK(r1_grade_plan(1, 1, &g, &cv) == 1 && g == 0.0f && cv == (expect_on ? 1 : 0));
        CHECK(r1_grade_plan(0, 1, &g, &cv) == 2 && g == (expect_on ? 0.8f : 0.0f));
        pc_set_gamma(1.0f); g_pc_cvd_mode = 0;
    }
    /* V6: RSX_SHARPEN parsed as OLD (or 0 with RFOM_SHARPEN_PASS=0); the define holds the exact float */
    {
        const char* vals[] = { NULL, "", "0", "0.25", "0.5", "0.8", "1", "2", "2.5", "-1", "abc", "1e-3", "0.3333333", "7" };
        for (unsigned i = 0; i < sizeof vals / sizeof *vals; i++) {
            char e[48]; snprintf(e, sizeof e, "RSX_SHARPEN=%s", vals[i] ? vals[i] : ""); _putenv(e);
            const float a = r1_sharpen_amount(), o = old_sharpen();
            CHECK(expect_on ? a == o : a == 0.0f); n++;
            char b[sizeof kR1SharpenHLSL + 48];
            const int ok = r1_sharpen_hlsl(a, b, sizeof b);
            CHECK(ok == (a > 0.0f));
            if (ok) {
                CHECK(!strncmp(b, "#define R1_SHARP ", 17) && (float)strtod(b + 17, NULL) == a);
                const char* nl = strchr(b, '\n');
                CHECK(nl && !strcmp(nl + 1, kR1SharpenHLSL));
                CHECK(!r1_sharpen_hlsl(a, b, 30));
            }
        }
        _putenv("RSX_SHARPEN=");
        { char z[sizeof kR1SharpenHLSL + 48]; CHECK(!r1_sharpen_hlsl(0.0f, z, sizeof z) && !r1_sharpen_hlsl(-1.0f, z, sizeof z) && !r1_sharpen_hlsl(NAN, z, sizeof z)); }
        CHECK(file_has(kR1SharpenHLSL, "  float3 n = at(p + int2(0, -1), m) + at(p + int2(0, 1), m)\n"
                                       "           + at(p + int2(-1, 0), m) + at(p + int2(1, 0), m);\n"
                                       "  c = saturate(c + R1_SHARP * (c * 4 - n) * 0.5);\n"));
        CHECK(file_has(kR1SharpenHLSL, "src.Load(int3(clamp(p, int2(0, 0), m), 0))"));
        /* CE (mask at the source texels, clamped, then the bilinear scale) == OLD (mask of bilinear samples at
         * +-1 source texel at each output pixel) wherever OLD's saturate doesn't clip, inside the edge half-texel */
        enum { W = 23, H = 17 };
        static double im[W * H], sh[W * H];
        unsigned seed = 7u;
        for (int i = 0; i < W * H; i++) { seed = seed * 1103515245u + 12345u; im[i] = 0.35 + 0.3 * ((seed >> 8) & 0xFFFF) / 65535.0; }
        const double s = 0.5;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            #define P(X, Y) im[(((Y) < 0 ? 0 : (Y) >= H ? H - 1 : (Y)) * W) + ((X) < 0 ? 0 : (X) >= W ? W - 1 : (X))]
            const double c = P(x, y), nn = P(x, y - 1) + P(x, y + 1) + P(x - 1, y) + P(x + 1, y);
            #undef P
            sh[y * W + x] = sat(c + s * (c * 4 - nn) * 0.5);
        }
        const int ow[2] = { 61, 16 }, oh[2] = { 44, 12 };   /* up and down */
        double worst = 0; int pts = 0;
        for (int k = 0; k < 2; k++)
            for (int y = 0; y < oh[k]; y++) for (int x = 0; x < ow[k]; x++) {
                const double u = (x + 0.5) / ow[k], v = (y + 0.5) / oh[k], tu = 1.0 / W, tv = 1.0 / H;
                if (u * W < 1.5 || u * W > W - 1.5 || v * H < 1.5 || v * H > H - 1.5) continue;
                const double c = bil(im, W, H, u, v);
                const double nn = bil(im, W, H, u, v - tv) + bil(im, W, H, u, v + tv) + bil(im, W, H, u - tu, v) + bil(im, W, H, u + tu, v);
                const double old = c + s * (c * 4 - nn) * 0.5;
                if (old <= 0 || old >= 1) continue;
                const double d = fabs(bil(sh, W, H, u, v) - old);
                if (d > worst) worst = d;
                pts++;
            }
        CHECK(pts > 500 && worst < 1e-12);
    }
    /* V9: the 16^3 table against OLD's, to the bit, for good and bad files and every RFOM_LUT / _MIX form */
    {
        static float a[4096 * 4], b[4096 * 4];
        _mkdir("luts");
        write_cube("luts\\t2.cube", 2, 1, "LUT_3D_SIZE 2", 0);
        write_cube("luts\\t16.cube", 16, 0, "LUT_3D_SIZE 16", 0);
        write_cube("luts\\t33.cube", 33, 1, "LUT_3D_SIZE 33", 0);
        write_cube("luts\\t64.cube", 64, 1, "  LUT_3D_SIZE 64", 0);
        write_cube("luts\\t1.cube", 1, 1, "LUT_3D_SIZE 1", 0);
        write_cube("luts\\t65.cube", 65, 1, "LUT_3D_SIZE 65", 0);
        write_cube("luts\\short.cube", 8, 1, "LUT_3D_SIZE 8", 1);
        write_cube("luts\\oned.cube", 8, 1, "LUT_1D_SIZE 8", 0);
        write_cube("luts\\t8.lut", 8, 1, "LUT_3D_SIZE 8", 0);
        write_cube("luts\\off.cube", 8, 1, "LUT_3D_SIZE 8", 0);   /* "off" / "0" switch it off even when such a file exists (OLD) */
        write_cube("luts\\0.cube", 8, 1, "LUT_3D_SIZE 8", 0);
        const char* names[] = { "t2", "t16", "t33", "t64", "t1", "t65", "short", "oned", "t8.lut", "missing", "0", "off", "OFF", "" };
        const int good[] = { 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0 };
        const char* mixes[] = { NULL, "100", "50", "0", "-10", "150", "abc", "33.3" };
        for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
            for (unsigned m = 0; m < sizeof mixes / sizeof *mixes; m++) {
                char e[64]; snprintf(e, sizeof e, "RFOM_LUT=%s", names[i]); _putenv(e);
                snprintf(e, sizeof e, "RFOM_LUT_MIX=%s", mixes[m] ? mixes[m] : ""); _putenv(e);
                memset(a, 0x7F, sizeof a); memset(b, 0x7F, sizeof b);
                const int ra = r1_lut_load(a), rb = old_lut_init(b);
                CHECK(ra == rb && ra == good[i]);
                CHECK(!ra || memcmp(a, b, sizeof a) == 0); n++;
            }
        _putenv("RFOM_LUT="); _putenv("RFOM_LUT_MIX=");
        CHECK(!r1_lut_load(a));
        /* identity at full mix: every texel CE's lutf reads is the input */
        _putenv("RFOM_LUT=t16");
        CHECK(r1_lut_load(a));
        for (int z = 0; z < 16; z++) for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
            const float* p = tex_lutf(a, x, y, z);
            CHECK(fabsf(p[0] - x / 15.0f) < 1e-5f && fabsf(p[1] - y / 15.0f) < 1e-5f && fabsf(p[2] - z / 15.0f) < 1e-5f && p[3] == 1.0f);
        }
        _putenv("RFOM_LUT=");
        const char* rm[] = { "t2.cube", "t16.cube", "t33.cube", "t64.cube", "t1.cube", "t65.cube", "short.cube", "oned.cube", "t8.lut", "off.cube", "0.cube" };
        for (unsigned i = 0; i < sizeof rm / sizeof *rm; i++) { char p[64]; snprintf(p, sizeof p, "luts\\%s", rm[i]); remove(p); }
        _rmdir("luts");
    }
    CHECK(file_has(kR1GradeHLSL, old_cvd));
    {
        char b[sizeof kR1GradeHLSL + 48];
        CHECK(r1_grade_hlsl(3, 0, b, sizeof b) && !strncmp(b, "#define R1_CVD 3\n#define R1_LUT 0\n", 34) && !strcmp(b + 34, kR1GradeHLSL));
        CHECK(r1_grade_hlsl(0, 7, b, sizeof b) && !strncmp(b, "#define R1_CVD 0\n#define R1_LUT 1\n", 34) && !strcmp(b + 34, kR1GradeHLSL));
        CHECK(!r1_grade_hlsl(1, 1, b, 40));
    }
    CHECK(file_has(kR1GradeHLSL, "#if R1_LUT\n  c = grade(c);\n#endif\n  if (k.x > 0) c = pow(saturate(c), k.x);\n  if (R1_CVD > 0) c = cvd(c, R1_CVD);\n"));
    CHECK(file_has(kR1GradeHLSL, old_grade));
    CHECK(file_has(kR1GradeHLSL, "#if R1_LUT\nTexture2D<float4> lutt : register(t1);\n"
                                 "float3 lutf(int3 i) { return lutt.Load(int3(i.y * 16 + i.x, i.z, 0)).rgb; }\n"));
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
            CHECK(file_has(t, "r1_pc_grade.h\"\nstatic VkPipeline s_r1_grade_pso[2][4];"));
            CHECK(file_has(t, "static u32 s_r1_grade_obj, s_r1_cvd_obj, s_r1_lut_tex;\nstatic int s_r1_lut_on;\nstatic float s_r1_lut_tab[4096 * 4];\n"));
            CHECK(file_has(t, "s_r1_lut_on = r1_lut_load(s_r1_lut_tab);\n"));
            CHECK(file_has(t, "const int r1_want = r1_l ? s_r1_lut_on && (!r1_m || r1_cvd_pass_on()) : (r1_m ? r1_cvd_pass_on() : r1_gamma_pass_on());\n"
                              "            if (r1_want && r1_grade_hlsl(r1_m, r1_l, r1_t, sizeof r1_t))\n"
                              "                s_r1_grade_pso[r1_l][r1_m] = eng_helper_pso(eng_module(r1_t,"));
            CHECK(file_has(t, "const int r1_lt = s_r1_lut_on && s_r1_lut_tex && eng_obj(s_r1_lut_tex) ? 1 : 0;\n"
                              "                const int r1_plan = r1_grade_plan(s_hdr_on && s_present_hdr_pso, r1_lt, &r1_g, &r1_cv);\n"
                              "                const VkPipeline r1_pso = s_r1_grade_pso[r1_lt][r1_cv];\n"));
            CHECK(file_has(t, "if (r1_co) { if (r1_lt) eng_helper_t1(s_r1_lut_tex); eng_present_pass(r1_pso, shown, r1_co); shown = r1_co; }"));
            CHECK(file_has(t, "if (r1_plan == 2 && r1_pso && r1_gs) {"));
            CHECK(file_has(t, "eng_helper_constants(r1_k, 8);\n                            if (r1_lt) eng_helper_t1(s_r1_lut_tex);\n"
                              "                            eng_present_pass(r1_pso, shown, r1_go); shown = r1_go;"));
            CHECK(file_has(t, "for (int r1_m = 0; r1_m < 8; r1_m++) {\n            if (s_r1_grade_pso[r1_m >> 2][r1_m & 3]) vkDestroyPipeline("));
            /* V9: texture 256x16 RGBA32F, the table uploaded as is, recorded before this submit's records are encoded */
            CHECK(file_has(t, "s_r1_lut_tex = eng_image(OBJ_TEXTURE, VK_FORMAT_R32G32B32A32_SFLOAT, 256, 16, 1, 1,"));
            const char* up = strstr(t, "eng_upload_rows(s_r1_lut_tex, 0, 0, 256, 16, s_r1_lut_tab, 256 * 16, 16);");
            const char* sub = strstr(t, "static void eng_submit(u32 present_surface, int wait)");
            const char* enc = sub ? strstr(sub, "    eng_encode_records();") : NULL;
            CHECK(sub && up && enc && sub < up && up < enc);
            CHECK(file_has(t, "s_obj_count = s_obj_free_count = s_retired_count = 0;\n    s_r1_grade_obj = s_r1_cvd_obj = s_r1_lut_tex = s_r1_sharp_obj = 0;"));
            /* V6: built from the baked amount, a source-size pass right after FXAA, before LUT / cvd / HDR / area */
            CHECK(file_has(t, "static VkPipeline s_r1_sharp_pso;\nstatic u32 s_r1_sharp_obj;\n"));
            CHECK(file_has(t, "if (r1_sharpen_hlsl(r1_sharpen_amount(), r1_s, sizeof r1_s))\n"
                              "            s_r1_sharp_pso = eng_helper_pso(eng_module(r1_s, RSX_SPV_STAGE_FRAGMENT, \"present r1 sharpen\"), VK_FORMAT_R8G8B8A8_UNORM);"));
            CHECK(file_has(t, "const u32 r1_so = eng_present_target(&s_r1_sharp_obj, src->w, src->h);\n"
                              "                    if (r1_so) { eng_present_pass(s_r1_sharp_pso, shown, r1_so); shown = r1_so; }"));
            CHECK(file_has(t, "if (s_r1_sharp_pso) vkDestroyPipeline(s_dev, s_r1_sharp_pso, NULL);\n        s_r1_sharp_pso = VK_NULL_HANDLE;"));
            {
                const char* f1 = strstr(t, "eng_present_pass(s_fxaa_pso, shown, aa)");
                const char* sp = strstr(t, "eng_present_pass(s_r1_sharp_pso, shown, r1_so)");
                const char* p1 = strstr(t, "eng_present_pass(r1_pso, shown, r1_co)");
                const char* a1 = strstr(t, "eng_present_pass(s_area_pso, shown, ar2)");
                CHECK(f1 && sp && p1 && a1 && f1 < sp && sp < p1 && sp < a1);
            }
            /* HDR: LUT / colour-blind before the HDR pass reads `shown` */
            const char* pc = strstr(t, "eng_present_pass(r1_pso, shown, r1_co)");
            const char* hd = strstr(t, "eng_present_pass(s_present_hdr_pso, shown, ho)");
            CHECK(pc && hd && pc < hd);
            /* order: FXAA, the HDR / area pass, gamma, then the blit from `shown` */
            const char* fx = strstr(t, "eng_present_pass(s_fxaa_pso, shown, aa)");
            const char* ar = strstr(t, "eng_present_pass(s_area_pso, shown, ar2)");
            const char* gm = strstr(t, "eng_present_pass(r1_pso, shown, r1_go)");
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
    printf("r1_pc_grade: %d OLD sharpen / gamma / colour-blind / LUT cases match, expect_on=%d\n", n, expect_on);
    return 0;
}
