/* V11: r1_shadow_scale.h (OLD aux_scale / surf_screen_shaped rules) + the hooks in the generated
 * rsx_vulkan_engine.c (argv[1]) and rsx_vulkan_encode.inc (argv[2]) ("-" = skip); argv[3] "off" = R1_CE_SHADOW_SCALE=0 set. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r1_shadow_scale.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    char* s = (char*)malloc(8u << 20);
    size_t n = fread(s, 1, (8u << 20) - 1, f); s[n] = 0; fclose(f);
    return s;
}
static unsigned count(const char* s, const char* needle)
{
    unsigned n = 0;
    for (const char* p = s; (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

int main(int argc, char** argv)
{
    /* aux: given, else min(scale, 2); R1_CE_SHADOW_SCALE=0 = the main scale */
    CHECK(r1_ss_aux_for(3.0f, NULL, "2") == 2.0f);
    CHECK(r1_ss_aux_for(1.5f, NULL, "2") == 2.0f);            /* play.py's pre-fit aux may exceed RSX_SCALE */
    CHECK(r1_ss_aux_for(3.0f, NULL, "0") == 2.0f);
    CHECK(r1_ss_aux_for(3.0f, NULL, NULL) == 2.0f);
    CHECK(r1_ss_aux_for(1.5f, NULL, "0") == 1.5f);
    CHECK(r1_ss_aux_for(1.5f, NULL, "abc") == 1.5f);
    CHECK(r1_ss_aux_for(1.5f, "0", "2") == 1.5f);
    CHECK(r1_ss_aux_for(1.5f, "1", "2") == 2.0f);
    if (argc > 3 && !strcmp(argv[3], "off"))
        CHECK(r1_ss_aux_for(1.5f, getenv("R1_CE_SHADOW_SCALE"), "2") == 1.5f);

    /* OLD surf_screen_shaped: the scene, the 320x192 bloom and 80x48 blur buffers stay; the maps don't */
    CHECK(r1_ss_fx(1280, 720, 1.5f, 2.0f, 0, 1280, 720) == 1.5f);
    CHECK(r1_ss_fx(320, 192, 1.5f, 2.0f, 0, 1280, 720) == 1.5f);
    CHECK(r1_ss_fx(80, 48, 1.5f, 2.0f, 0, 1280, 720) == 1.5f);
    CHECK(r1_ss_fx(640, 360, 1.5f, 2.0f, 0, 0, 0) == 1.5f);   /* no display yet: 1280x720 */
    CHECK(r1_ss_fx(96, 96, 1.5f, 2.0f, 0, 1280, 720) == 2.0f);
    CHECK(r1_ss_fx(224, 320, 3.0f, 2.0f, 0, 1280, 720) == 2.0f);
    CHECK(r1_ss_fx(800, 800, 3.0f, 2.0f, 0, 1280, 720) == 2.0f);
    CHECK(r1_ss_fx(96, 96, 1.5f, 2.0f, 1, 1280, 720) == 1.5f);   /* turned off */
    CHECK(r1_ss_fx(96, 96, 1.5f, 1.5f, 0, 1280, 720) == 1.5f);
    CHECK(r1_sc_dimf(96, 2.0f) == 192 && r1_sc_dimf(81, 1.5f) == 122 && r1_sc_dimf(1, 0.25f) == 1);
    { unsigned x = 1, y = 1, w = 3, h = 3; r1_sc_rectf(&x, &y, &w, &h, 1.5f); CHECK(x == 2 && y == 2 && w == 4 && h == 4); }

    /* pins: a WPOS program or a depth of another scale in an aux pass turns aux off once */
    s_r1_aux = 2.0f;
    CHECK(!r1_ss_check(1.5f, 1.5f, 1, 1.5f));                 /* WPOS into a main-scale target: fine */
    CHECK(!r1_ss_check(1.5f, 2.0f, 0, 2.0f));                 /* a map and its own depth */
    CHECK(!r1_ss_check(1.5f, 1.0f, 0, 1.5f));                 /* CE's own small-target case: not ours */
    CHECK(!r1_ss_take_rescale());
    CHECK(r1_ss_check(1.5f, 2.0f, 0, 1.5f) && s_r1_aux_killed);
    CHECK(r1_ss_take_rescale() && !r1_ss_take_rescale());
    CHECK(!r1_ss_check(1.5f, 2.0f, 1, 2.0f));                 /* already off */
    s_r1_aux_killed = 0;
    CHECK(r1_ss_check(1.5f, 2.0f, 1, 2.0f) && r1_ss_take_rescale());
    s_r1_aux_killed = 0; s_r1_aux = 1.0f;
    CHECK(!r1_ss_check(1.5f, 1.0f, 1, 1.0f));                 /* aux x1 = unscaled: WPOS undivided already */
    s_r1_aux = 1.5f;
    CHECK(!r1_ss_check(1.5f, 1.5f, 1, 2.0f));

    if (argc > 2 && strcmp(argv[1], "-")) {
        char* eng = slurp(argv[1]);
        char* enc = slurp(argv[2]);
        CHECK(eng && enc);
        if (eng && enc) {
            CHECK(strstr(eng, "r1_ss_read(s_scale); }   /* V11 */"));
            CHECK(strstr(eng, "const u32 sw = r1_sc_dimf(w, r1fx), sh = r1_sc_dimf(h, r1fx);"));
            CHECK(strstr(eng, "return eng_depth_target_create_host(r1_sc_dimf(w, r1fx), r1_sc_dimf(h, r1fx), w, h);"));
            CHECK(strstr(eng, "const u32 w = gw == t->gw ? t->w : r1_sc_dimf(gw, r1fx);"));
            CHECK(strstr(eng, "const double r1q = (qv & ENG_Q_AUX)"));
            CHECK(strstr(enc, "const float f = scaled ? s_r1_pass_fx : 1.0f;"));
            CHECK(strstr(enc, "| (r1fx == s_r1_aux && s_r1_aux != s_scale ? ENG_Q_AUX : 0u)"));
            CHECK(strstr(enc, "const float r1fx = r1_target_fx(o->gw, o->gh);"));
            CHECK(strstr(enc, "if (s_scale != os || r1_ss_take_rescale()) eng_rescale();"));
            /* the pass's scale is set before its viewport is made */
            const char* set = strstr(enc, "s_r1_pass_fx = r1fx;");
            const char* use = set ? strstr(set, "eng_vp_sc(r, scaled, tw, th, &vp, &sc);") : NULL;
            CHECK(set && use);
            /* no target size or rectangle left on the single scale */
            CHECK(count(eng, "sc_rect(&") == 0 && count(enc, "sc_rect(&") == 0);
            CHECK(count(eng, "? sc_dim(") == 0 && count(enc, "? sc_dim(") == 0 && count(eng, "= sc_dim(w)") == 0);
            CHECK(count(eng, "eng_scales(") == 2 && count(enc, "eng_scales(") == 0);   /* its definition + r1_target_fx */
        }
        free(eng); free(enc);
    }
    if (fails) return 1;
    puts("r1_shadow_scale ok");
    return 0;
}
