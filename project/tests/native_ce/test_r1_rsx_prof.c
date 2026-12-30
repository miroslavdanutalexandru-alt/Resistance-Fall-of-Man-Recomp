/* D1: the F3 overlay RSX line on the CE Vulkan engine (r1_rsx_prof.h): OLD rsx_prof_sample windows. */
#define R1_RSX_PROF_NO_HOST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r1_rsx_prof.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b) { b[fread(b, 1, (size_t)n, f)] = 0; }
    fclose(f);
    return b;
}
static int count(const char* s, const char* needle)
{
    int n = 0;
    for (const char* p = s; (p = strstr(p, needle)) != NULL; p++) n++;
    return n;
}

int main(int argc, char** argv)
{
    double fps = -1, dpf = -1, upd = -1;
    /* off: nothing counted, nothing published */
    {
        r1_rsx_prof p; memset(&p, 0, sizeof p);
        for (int i = 0; i < 200; i++) { r1_rsx_prof_encoded(&p, 100, 50.0); r1_rsx_prof_frame(&p, 1000.0 + i * 16667.0); }
        CHECK(!r1_rsx_prof_get(&p, &fps, &dpf, &upd) && fps == -1);
    }
    /* 60 fps, 1200 draws a frame in two submits, 3000 us of encode a frame */
    {
        r1_rsx_prof p; memset(&p, 0, sizeof p);
        r1_rsx_prof_set(&p, 1);
        double t = 1e6;
        r1_rsx_prof_encoded(&p, 999, 99999.0);   /* before the first present: dropped (reset) */
        r1_rsx_prof_frame(&p, t);                /* window starts */
        CHECK(!r1_rsx_prof_get(&p, &fps, &dpf, &upd));
        for (int i = 1; i <= 30 && !p.seq; i++) {
            r1_rsx_prof_encoded(&p, 700, 1750.0);
            r1_rsx_prof_encoded(&p, 500, 1250.0);
            t += 1e6 / 60.0 + (i == 30 ? 1.0 : 0.0);
            r1_rsx_prof_frame(&p, t);
        }
        CHECK(r1_rsx_prof_get(&p, &fps, &dpf, &upd));
        CHECK(fps > 59.9 && fps < 60.1);
        CHECK(dpf > 1199.9 && dpf < 1200.1);
        CHECK(upd > 2.4999 && upd < 2.5001);
        CHECK(p.frames == 0 && p.draws == 0);    /* next window */
        /* a second window at 30 fps, fewer draws */
        for (int i = 1; i <= 16; i++) { r1_rsx_prof_encoded(&p, 400, 400.0); t += 1e6 / 30.0; r1_rsx_prof_frame(&p, t); }
        CHECK(r1_rsx_prof_get(&p, &fps, &dpf, &upd) && fps > 29.9 && fps < 30.1 && dpf == 400.0 && upd == 1.0);
        /* off and on again: a fresh window, the last one kept until then */
        r1_rsx_prof_set(&p, 0);
        r1_rsx_prof_encoded(&p, 5, 5.0); r1_rsx_prof_frame(&p, t + 1e6);
        CHECK(p.draws == 0 && r1_rsx_prof_get(&p, &fps, &dpf, &upd) && dpf == 400.0);
        r1_rsx_prof_set(&p, 1);
        CHECK(p.reset);
        r1_rsx_prof_frame(&p, t + 2e6);
        CHECK(!p.reset && p.frames == 0 && p.t0_us == t + 2e6);
        /* no draws: 0 us/draw, not a division by zero */
        for (int i = 1; i <= 31; i++) r1_rsx_prof_frame(&p, t + 2e6 + i * 16667.0);
        CHECK(r1_rsx_prof_get(&p, &fps, &dpf, &upd) && dpf == 0.0 && upd == 0.0);
    }
    /* the hooks: argv[1] = generated rsx_vulkan_encode.inc, argv[2] = rfom_pcfeat.cpp, argv[3] = rfom_pcextra.cpp */
    if (argc > 1 && strcmp(argv[1], "-")) {
        char* src = slurp(argv[1]);
        CHECK(src != NULL);
        if (src) {
            CHECK(count(src, "void rsx_prof_enable(int on) { r1_rsx_prof_set(&s_r1_prof, on); }") == 1);
            CHECK(count(src, "int rsx_prof_sample(double* fps") == 1);
            const char* t0 = strstr(src, "const double r1_prof_t = s_r1_prof.on");
            const char* enc = strstr(src, "    eng_encode_records();");
            const char* acc = strstr(src, "r1_rsx_prof_encoded(&s_r1_prof, r1_nd,");
            const char* subm = strstr(src, "vkQueueSubmit(s_queue, 1, &si");
            const char* fr = strstr(src, "r1_rsx_prof_frame(&s_r1_prof, r1_rsx_prof_now_us());");
            const char* pres = strstr(src, "const VkResult pr = vkQueuePresentKHR(s_queue, &pi);");
            CHECK(t0 && enc && acc && subm && fr && pres && t0 < enc && enc < acc && acc < subm && subm < fr && fr < pres);
            CHECK(count(src, "r1_rsx_prof_frame(&s_r1_prof,") == 1 && count(src, "r1_rsx_prof_encoded(&s_r1_prof,") == 1);
            free(src);
        }
    }
    if (argc > 3) {
        char* pf = slurp(argv[2]);
        char* px = slurp(argv[3]);
        CHECK(pf && px);
        if (pf && px) {
            /* the RSX line and rsx_prof_enable are built for CE; Reflex stays out (rfom_reflex.cpp not linked) */
            const char* line = strstr(pf, "if (rsx_prof_sample(&fr, &dpf, &upd))");
            const char* guard = strstr(pf, "#ifndef R1_NATIVE_CE_HOST\n    {   // NVIDIA Reflex");
            if (!guard) guard = strstr(pf, "#ifndef R1_NATIVE_CE_HOST\r\n    {   // NVIDIA Reflex");
            CHECK(line && guard && line < guard);
            CHECK(!strstr(pf, "#ifndef R1_NATIVE_CE_HOST\r\n            rsx_prof_enable") &&
                  !strstr(pf, "#ifndef R1_NATIVE_CE_HOST\n            rsx_prof_enable"));
            CHECK(strstr(pf, "            rsx_prof_enable(prof_on);") != NULL);
            CHECK(!strstr(px, "#ifndef R1_NATIVE_CE_HOST\r\n        rsx_prof_enable") &&
                  !strstr(px, "#ifndef R1_NATIVE_CE_HOST\n        rsx_prof_enable") &&
                  !strstr(px, "#ifndef R1_NATIVE_CE_HOST\r\n    { static double next = 0; const double n = now_s();   /* the profiler") &&
                  !strstr(px, "#ifndef R1_NATIVE_CE_HOST\n    { static double next = 0; const double n = now_s();   /* the profiler"));
            CHECK(count(px, "rsx_prof_enable(") == 3);
        }
        free(pf); free(px);
    }
    if (fails) { fprintf(stderr, "%d failures\n", fails); return 1; }
    printf("r1_rsx_prof ok\n");
    return 0;
}
