/* C3: r1_hud169.h against OLD RSX_HUD_FIX / RFOM_HUD_EDGES (rsx_d3d12_backend.c 15608-15640,
 * rsx_dlssg_hud.inc fg_hud_why / fg_hud_blend, gl_blend_factor_d3d / gl_blend_op_d3d), copied below,
 * plus the hooks in the generated draw engine.
 * argv[1]: 1 = defaults (fix + edges on), 0 = RSX_HUD_FIX=0 (or RFOM_HUD_169=0), 2 = RFOM_HUD_EDGES=0.
 * argv[2]: the generated rsx_draw_engine.c. */
#include "r1_hud169.h"
#include <stdint.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
                                      fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

/* ---- OLD, verbatim apart from the D3D12 enum values spelled out ---- */
enum { B_ZERO = 1, B_ONE = 2, B_SRC_COLOR = 3, B_INV_SRC_COLOR = 4, B_SRC_ALPHA = 5, B_INV_SRC_ALPHA = 6,
       B_DEST_ALPHA = 7, B_INV_DEST_ALPHA = 8, B_DEST_COLOR = 9, B_INV_DEST_COLOR = 10, B_SRC_ALPHA_SAT = 11,
       B_BLEND_FACTOR = 14, B_INV_BLEND_FACTOR = 15 };
enum { OP_ADD = 1, OP_SUBTRACT = 2, OP_REV_SUBTRACT = 3, OP_MIN = 4, OP_MAX = 5 };
static uint8_t old_factor(uint32_t f, int is_alpha)
{
    switch (f & 0xFFFF) {
    case 0x0000: return B_ZERO;
    case 0x0001: return B_ONE;
    case 0x0300: return is_alpha ? B_SRC_ALPHA     : B_SRC_COLOR;
    case 0x0301: return is_alpha ? B_INV_SRC_ALPHA : B_INV_SRC_COLOR;
    case 0x0302: return B_SRC_ALPHA;
    case 0x0303: return B_INV_SRC_ALPHA;
    case 0x0304: return B_DEST_ALPHA;
    case 0x0305: return B_INV_DEST_ALPHA;
    case 0x0306: return is_alpha ? B_DEST_ALPHA     : B_DEST_COLOR;
    case 0x0307: return is_alpha ? B_INV_DEST_ALPHA : B_INV_DEST_COLOR;
    case 0x0308: return B_SRC_ALPHA_SAT;
    case 0x8001: return B_BLEND_FACTOR;
    case 0x8002: return B_INV_BLEND_FACTOR;
    case 0x8003: return B_BLEND_FACTOR;
    case 0x8004: return B_INV_BLEND_FACTOR;
    default:     return B_ONE;
    }
}
static uint8_t old_op(uint32_t e)
{
    switch (e & 0xFFFF) {
    case 0x8007: return OP_MIN;
    case 0x8008: return OP_MAX;
    case 0x800A: return OP_SUBTRACT;
    case 0x800B: return OP_REV_SUBTRACT;
    default:     return OP_ADD;
    }
}
static int old_blend(uint32_t k)
{
    if (!(k & 1u)) return 0;
    const uint32_t sc = (k >> 1) & 31u, dc = (k >> 6) & 31u, oc = (k >> 21) & 7u;
    if (oc != (uint32_t)OP_ADD) return 0;
    if ((sc == B_SRC_ALPHA || sc == B_ONE) && dc == B_INV_SRC_ALPHA) return 1;
    if ((sc == B_SRC_ALPHA || sc == B_ONE) && dc == B_ONE) return 1;
    return 0;
}
typedef struct { uint32_t fp_addr, rt_mrt0, nrt, cull, cmask, samp_disp, tex_rt, blend_key; int cur_m0; } OldRec;
static int old_why(const OldRec* dr)
{
    if (!dr->fp_addr || dr->rt_mrt0 || dr->cur_m0 >= 0 || dr->nrt != 1) return 1;
    const uint32_t c = dr->cull;
    if (!(c & 0x100u) || (c & 0x400u)) return 2;
    if ((c & 0x200u) && ((c >> 12) & 7u) != 7u) return 3;
    if (c >> 24) return 4;
    if ((dr->cmask & 7u) != 7u) return 5;
    if (dr->samp_disp) return 6;
    if (dr->tex_rt) return 7;
    if (!old_blend(dr->blend_key)) return 8;
    return 0;
}
/* OLD's replay-loop squeeze: f_vp (x, w) and f_sc (l, r) in pixels of a W wide frame, hb in the
 * viewport's NDC; hv / hs out. */
static void old_squeeze(float m, float W, float vx, float vw, long sl, long sr, int hb_ok, float hb_x0, float hb_x1,
                        int edges_on, float* hvx, float* hvw, long* hsl, long* hsr)
{
    const float cx = W * 0.5f;
    float tx = cx + (vx - cx) / m, tw = vw / m;
    if (hb_ok) {
        const float X0 = vx + (hb_x0 + 1.0f) * 0.5f * vw;
        const float X1 = vx + (hb_x1 + 1.0f) * 0.5f * vw;
        const int el = X0 <= W * 0.02f, er = X1 >= W * 0.98f;
        if ((el || er) && X1 - X0 > 0.5f) {
            const float L = el ? X0 : cx + (X0 - cx) / m, R = er ? X1 : cx + (X1 - cx) / m;
            const float k = (R - L) / (X1 - X0);
            tx = L + (vx - X0) * k; tw = vw * k;
        }
    }
    *hsl = sl; *hsr = sr;
    if (edges_on) {
        const float k = tw / vw;
        long l = (long)floorf(tx + ((float)sl - vx) * k + 0.5f);
        long r = (long)floorf(tx + ((float)sr - vx) * k + 0.5f);
        if (l < 0) l = 0;
        if (r > (long)W) r = (long)W;
        *hsl = l; *hsr = r;
    }
    *hvx = tx; *hvw = tw;
}

static uint32_t rng = 12345u;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
static float frnd(float a, float b) { return a + (b - a) * (float)(rnd() & 0xFFFFu) / 65535.0f; }

static void test_classifier(void)
{
    static const uint32_t facs[] = { 0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x308,
                                     0x8001, 0x8002, 0x8003, 0x8004, 0x1234 };
    static const uint32_t eqs[] = { 0, 0x8006, 0x8007, 0x8008, 0x800A, 0x800B };
    static const uint32_t funcs[] = { 0x200, 0x201, 0x203, 0x206, 0x207, 0 };
    int hud = 0, n = 0;
    for (int i = 0; i < 200000; i++) {
        r1_hud_draw d;
        d.fixed = (rnd() % 16) == 0;
        d.n_targets = (rnd() % 8) ? 1u : 1u + rnd() % 3u;
        d.depth_write = (rnd() % 3) == 0;
        d.depth_test = rnd() & 1u;
        d.depth_func = funcs[rnd() % 6];
        d.stencil = (rnd() % 8) == 0;
        d.color_mask = (rnd() % 4) ? 0x01010101u : ((rnd() & 1u ? 0xFFu : 0u) << 16 | (rnd() & 1u ? 0xFFu : 0u) << 8 |
                                                    (rnd() & 1u ? 0xFFu : 0u) | (rnd() & 1u ? 0xFFu : 0u) << 24);
        d.samples_target = (rnd() % 8) == 0;
        d.blend = (rnd() % 4) != 0;
        d.sf_rgb = (rnd() & 1u) ? (rnd() & 1u ? 0x302u : 1u) : facs[rnd() % 16];
        d.df_rgb = (rnd() & 1u) ? (rnd() & 1u ? 0x303u : 1u) : facs[rnd() % 16];
        d.eq_rgb = eqs[rnd() % 6];
        OldRec o;
        o.fp_addr = d.fixed ? 0u : 0x1000u;
        o.nrt = d.n_targets; o.rt_mrt0 = d.n_targets > 1; o.cur_m0 = d.n_targets > 1 ? 0 : -1;
        const uint32_t f = d.depth_func, fl = (f >= 0x200u && f <= 0x207u) ? (f & 7u) : 1u;
        o.cull = 0x100u | (d.depth_test ? 0x200u : 0u) | (d.depth_write ? 0x400u : 0u) | (fl << 12) | (d.stencil ? 0x3u << 24 : 0u);
        o.cmask = (((d.color_mask >> 16) & 0xFFu) ? 1u : 0u) | (((d.color_mask >> 8) & 0xFFu) ? 2u : 0u) |
                  ((d.color_mask & 0xFFu) ? 4u : 0u) | ((d.color_mask >> 24) ? 8u : 0u);
        o.samp_disp = 0; o.tex_rt = (uint32_t)d.samples_target;
        o.blend_key = (d.blend ? 1u : 0u) | ((uint32_t)old_factor(d.sf_rgb, 0) << 1) | ((uint32_t)old_factor(d.df_rgb, 0) << 6) |
                      ((uint32_t)old_op(d.eq_rgb) << 21);
        const int a = r1_hud_why(&d) == 0, b = old_why(&o) == 0;
        if (a != b && n++ < 10)
            CHECK(0, "classifier: CE %d OLD %d (fixed %d nt %u dw %u dt %u df %X st %u cm %08X rt %d bl %u %X/%X eq %X)",
                  a, b, d.fixed, d.n_targets, d.depth_write, d.depth_test, d.depth_func, d.stencil, d.color_mask,
                  d.samples_target, d.blend, d.sf_rgb, d.df_rgb, d.eq_rgb);
        hud += a;
    }
    CHECK(hud > 1000, "classifier: only %d HUD draws among the cases", hud);
}

static void test_squeeze(int edges_on)
{
    int scissor_exact = 0, scissor_n = 0, edge_cases = 0;
    for (int i = 0; i < 100000; i++) {
        const float W = (rnd() & 1u) ? 1280.0f : 1920.0f;
        const float m = (rnd() % 3) == 0 ? (21.0f / 9.0f) / (16.0f / 9.0f) : frnd(1.02f, 2.0f);
        float vx, vw;
        if (rnd() & 1u) { vx = 0.0f; vw = W; } else { vx = (float)(rnd() % (unsigned)(W / 2)); vw = (float)(1 + rnd() % (unsigned)(W - vx)); }
        const long sl = (long)(rnd() % (unsigned)W), sr = sl + 1 + (long)(rnd() % (unsigned)(W - (float)sl));
        /* the draw's extent in the guest viewport's NDC */
        const int hb_ok = edges_on && (rnd() % 4) != 0;
        float h0 = frnd(-1.2f, 1.0f), h1 = frnd(h0, 1.2f);
        if (rnd() % 3 == 0) { h0 = -1.0f; h1 = frnd(-0.9f, 1.0f); }
        if (rnd() % 3 == 0) { h1 = 1.0f; }
        float hvx, hvw; long hsl, hsr;
        old_squeeze(m, W, vx, vw, sl, sr, hb_ok, h0, h1, edges_on, &hvx, &hvw, &hsl, &hsr);
        /* CE: the guest viewport in the epilogue over a full-target host viewport */
        float xf[8] = { vw / W, 1, 1, 0, (vx + vw * 0.5f - W * 0.5f) / (W * 0.5f), 0, 0, 0 };
        const float x0n = (vx + (h0 + 1.0f) * 0.5f * vw) / W * 2.0f - 1.0f;
        const float x1n = (vx + (h1 + 1.0f) * 0.5f * vw) / W * 2.0f - 1.0f;
        float a, b;
        r1_hud_map(m, W, hb_ok, x0n, x1n, &a, &b);
        if (hb_ok && fabsf(a - 1.0f / m) > 1e-4f) edge_cases++;
        r1_hud_apply_xf(xf, a, b, W);
        const float nw = xf[0] * W, nx = (xf[4] + 1.0f) * 0.5f * W - nw * 0.5f;
        if (fabsf(nw - hvw) > 2e-3f * W || fabsf(nx - hvx) > 2e-3f * W) {
            CHECK(0, "viewport: W %g m %g vp %g+%g hb %d %g..%g: CE %g+%g OLD %g+%g", W, m, vx, vw, hb_ok, h0, h1, nx, nw, hvx, hvw);
            if (fails > 20) return;
        }
        unsigned sx = (unsigned)sl, sw = (unsigned)(sr - sl);
        if (edges_on) r1_hud_scissor(a, b, W, &sx, &sw);
        if (hsr > hsl) {
            scissor_n++;
            const long dl = (long)sx - hsl, dr = (long)(sx + sw) - hsr;
            if (!dl && !dr) scissor_exact++;
            else if (dl < -1 || dl > 1 || dr < -1 || dr > 1) {
                CHECK(0, "scissor: W %g m %g vp %g+%g sc %ld..%ld: CE %u..%u OLD %ld..%ld", W, m, vx, vw, sl, sr, sx, sx + sw, hsl, hsr);
                if (fails > 20) return;
            }
        }
    }
    CHECK(scissor_exact * 100 >= scissor_n * 99, "scissor: %d of %d exact", scissor_exact, scissor_n);
    if (edges_on) CHECK(edge_cases > 1000, "edges: only %d cases kept an edge", edge_cases);
}

static void test_extent(void)
{
    /* MOV o[0], v[0]; END (NV40 vertex program, little-endian words) */
    uint32_t uc[4];
    const uint32_t src0 = 2u | (3u << 8) | (2u << 10) | (1u << 12);
    uc[0] = (1u << 30) | (0x3Fu << 15);
    uc[1] = (0x01u << 22) | (src0 >> 9);
    uc[2] = (src0 & 0x1FFu) << 23;
    uc[3] = 1u | (0x3Fu << 7) | (0xFu << 13);
    static float consts[512][4];
    float verts[4][2][4];   /* attr 0 (position) at slot 1, attr 3 at slot 0 */
    const float xs[4] = { -0.5f, 0.25f, 0.9f, -0.1f };
    for (int k = 0; k < 4; k++) {
        verts[k][0][0] = 9.0f; verts[k][0][1] = verts[k][0][2] = verts[k][0][3] = 9.0f;
        verts[k][1][0] = xs[k] * 2.0f; verts[k][1][1] = 0.0f; verts[k][1][2] = 0.0f; verts[k][1][3] = 2.0f;
    }
    signed char slots[16];
    memset(slots, -1, sizeof slots);
    slots[3] = 0; slots[0] = 1;
    const float xf[8] = { 0.5f, 1, 1, 0, 0.1f, 0, 0, 0 };
    float x0 = 0, x1 = 0;
    const int ok = r1_hud_extent((const unsigned char*)uc, 1, &consts[0][0], (const unsigned char*)verts, 4, 32, slots, xf, &x0, &x1);
    CHECK(ok && fabsf(x0 - (-0.5f * 0.5f + 0.1f)) < 1e-6f && fabsf(x1 - (0.9f * 0.5f + 0.1f)) < 1e-6f,
          "extent: ok %d %g..%g", ok, x0, x1);
    verts[2][1][3] = -1.0f;   /* behind the eye: no extent */
    CHECK(!r1_hud_extent((const unsigned char*)uc, 1, &consts[0][0], (const unsigned char*)verts, 4, 32, slots, xf, &x0, &x1),
          "extent: a vertex behind the eye");
}

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = (char*)malloc((size_t)n + 1);
    if (s && fread(s, 1, (size_t)n, f) != (size_t)n) { free(s); s = NULL; }
    if (s) {
        long j = 0;
        for (long i = 0; i < n; i++) if (s[i] != '\r') s[j++] = s[i];
        s[j] = 0;
    }
    fclose(f);
    return s;
}
static int count(const char* s, const char* what)
{
    int n = 0;
    for (const char* p = s; (p = strstr(p, what)) != NULL; p += strlen(what)) n++;
    return n;
}

static void test_hooks(const char* path)
{
    char* s = slurp(path);
    CHECK(s, "cannot read %s", path);
    if (!s) return;
    CHECK(count(s, "r1_hud169.h\"") == 1, "hooks: header included once");
    CHECK(count(s, "if (s_stretch > 1.01f && r1_hud169_on() && n_targets == 1 && r1_hud_display(target)) {") == 1, "hooks: gate");
    CHECK(count(s, "if (rs->depth_write) s_r1_hud_scene = 1;") == 1, "hooks: scene flag");
    CHECK(count(s, "s_depth_draws = 0;\n    s_r1_hud_scene = 0;") == 1, "hooks: scene flag reset at present");
    CHECK(count(s, "!(hd.samples_target = r1_hud_samples_target(tex_mask))") == 1, "hooks: sampled targets");
    CHECK(count(s, "r1_hud_extent(r1_uc, r1_n, (const float*)g.rsx.constants, dc.out_verts, dc.n_verts,") == 1, "hooks: extent");
    CHECK(count(s, "r1_hud_scissor(r1_ha, r1_hb, W, &sx, &sw);\n        g.be->set_scissor(g.be->user, sx, sy, sw, sh);") == 1,
          "hooks: scissor before set_scissor");
    const char* ap = strstr(s, "r1_hud_apply_xf(xf, r1_ha, r1_hb, W);");
    const char* ep = strstr(s, "rsx_vp_set_epilogue_branch_bits(xf, rsx_dsp_reg(&g.rsx, 0x1FF8u));");
    const char* cv = strstr(s, "const u32 mark = g_rsx_canvas_mark, at = g.rsx.canvas_mark_at;");
    CHECK(ap && ep && cv && cv < ap && ap < ep, "hooks: xf squeezed after the canvas remap, before the epilogue is staged");
    free(s);
}

int main(int argc, char** argv)
{
    const int mode = argc > 1 ? atoi(argv[1]) : 1;
    CHECK(r1_hud169_on() == (mode != 0), "env: RSX_HUD_FIX on %d in mode %d", r1_hud169_on(), mode);
    CHECK(r1_hud_edges_on() == (mode == 1), "env: RFOM_HUD_EDGES on %d in mode %d", r1_hud_edges_on(), mode);
    test_classifier();
    test_squeeze(r1_hud_edges_on());
    test_extent();
    if (argc > 2) test_hooks(argv[2]);
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_hud169 mode %d: ok\n", mode);
    return 0;
}
