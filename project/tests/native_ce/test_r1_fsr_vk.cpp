/* V1 phase 1: the Vulkan FSR bridge's CPU half (r1_fsr_vk.inc over CE's rsx_dlss.cpp record side), offline.
 * Args: none = FSR native AA (ctest env FSR=1 FSR_SHARPNESS=0.25), "dlaa" = UPSCALER=dlaa (falls back to FSR),
 * "off" = nothing configured. */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "rsx_dlss.h"
#include <vulkan/vulkan.h>
#include "r1_fsr_vk.h"
#include <string>
#include <vector>
#include "ffx_api/ffx_api.h"
#include "ffx_api/ffx_upscale.h"

uint32_t r1_fsr_vk_create_flags();
void r1_fsr_vk_fill_dispatch(const rsx_dlss_vk_plan* p, ffxDispatchDescUpscale* d);

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static int near_(float a, float b, float e = 1e-5f) { return fabsf(a - b) <= e; }

static const float kH2[9] = { 0, 0.5f, 0.25f, 0.75f, 0.125f, 0.625f, 0.375f, 0.875f, 0.0625f };
static const float kH3[9] = { 0, 1 / 3.f, 2 / 3.f, 1 / 9.f, 4 / 9.f, 7 / 9.f, 2 / 9.f, 5 / 9.f, 8 / 9.f };

static float halton_(int i, int b) { float f = 1, r = 0; while (i > 0) { f /= b; r += f * (i % b); i /= b; } return r; }

static uint32_t s_frame = 0, s_flips = 0;
static float s_consts[512 * 4];
static uint32_t s_cuse[16];
static float s_eye[3];

static void set_cam(float ex, float ey, float ez, float objx)
{
    memset(s_consts, 0, sizeof s_consts);
    /* object -> world: identity rotation, translation objx along x */
    s_consts[256 * 4 + 0] = 1; s_consts[256 * 4 + 3] = objx;
    s_consts[257 * 4 + 1] = 1;
    s_consts[258 * 4 + 2] = 1;
    /* object -> clip = P x V x W, V = translate(-eye), P: x' = x, y' = 1.5y, z' = 1.001z - 10, w = z */
    const float t[3] = { objx - ex, -ey, -ez };
    float* c = s_consts + 264 * 4;
    c[0] = 1; c[3] = t[0];
    c[4 + 1] = 1.5f; c[4 + 3] = 1.5f * t[1];
    c[8 + 2] = 1.001f; c[8 + 3] = 1.001f * t[2] - 10.0f;
    c[12 + 2] = 1; c[12 + 3] = t[2];
    s_consts[467 * 4 + 0] = ex; s_consts[467 * 4 + 1] = ey; s_consts[467 * 4 + 2] = ez;
    s_eye[0] = ex; s_eye[1] = ey; s_eye[2] = ez;
    memset(s_cuse, 0, sizeof s_cuse);
    for (int i : { 256, 257, 258, 264, 265, 266, 267, 467 }) s_cuse[i >> 5] |= 1u << (i & 31);
}

static int draw(uint32_t rt, uint32_t z, uint32_t w, float* xf, int full = 0, int display = 0, int dw = 1, int cam = 1, uint64_t vs = 7)
{
    rsx_dlss_draw d = {};
    d.frame = s_frame; d.rt_handle = rt; d.rt_off = rt * 0x100000; d.rt_w = w; d.rt_h = w * 9 / 16;
    d.z_handle = z; d.z_off = z * 0x100000; d.depth_test = z != 0; d.depth_write = dw; d.full = full; d.nverts = 300;
    d.display = display; d.vs_hash = vs; d.fp_hash = 9;
    d.cuse = cam ? s_cuse : nullptr; d.consts = cam ? s_consts : nullptr;
    xf[0] = 1; xf[1] = 1; xf[2] = 1; xf[3] = 0; xf[4] = 0; xf[5] = 0; xf[6] = 0; xf[7] = 0;
    return rsx_dlss_note_draw(&d, xf, nullptr);
}
static void flip() { rsx_dlss_flip(); s_frame++; s_flips++; }
static void scene_draws(int n) { float xf[8]; for (int i = 0; i < n; i++) draw(5, 6, 1280, xf); }

int main(int argc, char** argv)
{
    const char* mode = argc > 1 ? argv[1] : "";
    if (!strcmp(mode, "off")) {   /* RSX_FSR=0: nothing configured, nothing hooked */
        CHECK(rsx_dlss_hooks_on() == 0);
        CHECK(rsx_dlss_vk_ready(1.0f) == 0);
        CHECK(rsx_dlss_active() == 0);
        float xf[8]; set_cam(0, 0, 0, 0);
        for (int f = 0; f < 3; f++) { scene_draws(25); flip(); }
        CHECK(draw(5, 6, 1280, xf) == 0 || (xf[4] == 0 && xf[5] == 0));
        rsx_dlss_vk_plan p; CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 0);
        return fails ? 1 : 0;
    }
    if (!strcmp(mode, "dlaa")) {   /* OLD: DLAA without its DLL is FSR; the Vulkan engine has FSR only */
        CHECK(rsx_dlss_wanted() == 1);
        CHECK(rsx_dlss_vk_ready(1.0f) == 1);
        CHECK(rsx_dlss_active() == 1);
        CHECK(near_(rsx_dlss_ratio(), 1.0f));
        return fails ? 1 : 0;
    }
    if (!strcmp(mode, "upscale")) {   /* V1 phase 6a: FSR_MODE=performance, the scene in the top-left half */
        CHECK(near_(rsx_dlss_ratio(), 0.5f));
        CHECK(rsx_dlss_vk_ready(1.0f) == 1);
        CHECK(near_(rsx_dlss_mip_bias(), -2.0f));
        set_cam(0, 0, 0, 0);
        float xf[8]; rsx_dlss_vk_plan p;
        scene_draws(25); flip();
        CHECK(rsx_dlss_scene_color() == 5);
        scene_draws(25);   /* not steady yet: drawn as is, the run only marks the frame */
        CHECK(draw(5, 6, 1280, xf) == 1 && xf[0] == 1 && xf[4] == 0);
        CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 0);
        flip();
        for (int f = 0; f < 3; f++) {
            const int i = (int)(s_flips % 32) + 1;   /* 32 phases at half size */
            const float jx = halton_(i, 2) - 0.5f, jy = halton_(i, 3) - 0.5f;
            scene_draws(24);
            /* the scene draws go into the top-left 640x360, jittered in render pixels; other targets are untouched */
            CHECK(draw(5, 6, 1280, xf) == 3);
            CHECK(near_(xf[0], 0.5f) && near_(xf[1], 0.5f));
            CHECK(near_(xf[4], (2.0f * jx / 640.0f) * 0.5f - 0.5f) && near_(xf[5], (-2.0f * jy / 360.0f) * 0.5f + 0.5f));
            CHECK(draw(7, 8, 1280, xf) == 0 && xf[0] == 1 && xf[4] == 0);
            CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 1);
            CHECK(p.w == 1280 && p.h == 720 && p.rw == 640 && p.rh == 360 && p.mode == 3);
            CHECK(p.k[32] == 640 && p.k[33] == 360 && p.k[40] == 1280 && p.k[41] == 720);
            ffxDispatchDescUpscale d; memset(&d, 0, sizeof d);
            r1_fsr_vk_fill_dispatch(&p, &d);
            CHECK(d.renderSize.width == 640 && d.renderSize.height == 360 && d.upscaleSize.width == 1280 && d.upscaleSize.height == 720);
            rsx_dlss_vk_end(&p, 1);
            flip();
        }
        return fails ? 1 : 0;
    }

    /* OLD's jitter phase count (rsx_fsr.inc fsr_jitter) */
    CHECK(rsx_dlss_vk_phases(1.0f) == 8);
    CHECK(rsx_dlss_vk_phases(1.0f / 1.5f) == 18);
    CHECK(rsx_dlss_vk_phases(1.0f / 1.7f) == 23);
    CHECK(rsx_dlss_vk_phases(0.5f) == 32);
    CHECK(rsx_dlss_vk_phases(0.1f) == 72);
    CHECK(rsx_dlss_vk_phases(0.0f) == 8);
    CHECK(rsx_dlss_vk_phases(2.0f) == 8);

    CHECK(rsx_dlss_hooks_on() == 1);
    CHECK(rsx_dlss_wanted() == 1);
    CHECK(near_(rsx_dlss_ratio(), 1.0f));
    CHECK(rsx_dlss_active() == 0);

    /* the scene target: the (colour, depth) pair with the most depth-tested draws, at least 20, not a display buffer
     * and at least 640 wide */
    set_cam(0, 0, 0, 0);
    float xf[8];
    /* 19 depth-tested draws are not enough for a scene target */
    for (int i = 0; i < 19; i++) draw(5, 6, 1280, xf);
    flip();
    CHECK(rsx_dlss_scene_color() == 0);
    for (int i = 0; i < 25; i++) draw(5, 6, 1280, xf);
    for (int i = 0; i < 10; i++) draw(7, 8, 1280, xf);
    for (int i = 0; i < 40; i++) draw(9, 10, 1280, xf, 0, 1);
    for (int i = 0; i < 40; i++) draw(11, 12, 320, xf);
    flip();
    CHECK(rsx_dlss_scene_color() == 5);
    CHECK(rsx_dlss_scene_depth() == 6);
    /* not ready yet: a scene draw is recognised but not jittered */
    CHECK(draw(5, 6, 1280, xf) == 1);
    CHECK(xf[4] == 0 && xf[5] == 0);
    rsx_dlss_vk_plan p;
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 0);

    CHECK(rsx_dlss_vk_ready(1.0f) == 1);
    CHECK(rsx_dlss_vk_ready(1.0f) == 1);
    CHECK(rsx_dlss_active() == 1);
    CHECK(near_(rsx_dlss_mip_bias(), 0.0f));

    /* first active frame: not steady (no run on the frame before), so no jitter; the run only marks the frame */
    scene_draws(24);
    CHECK(draw(5, 6, 1280, xf) == 1);
    CHECK(xf[4] == 0 && xf[5] == 0);
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 0);
    flip();
    CHECK(rsx_dlss_scene_color() == 5);

    /* steady: every scene draw (not full-screen ones, not other targets) gets the Halton(2,3) jitter, 8 phases */
    float seen_x[24], seen_y[24];
    for (int f = 0; f < 20; f++) {
        const uint32_t i = (s_flips % 8) + 1;
        const float jx = kH2[i] - 0.5f, jy = kH3[i] - 0.5f;
        scene_draws(24);
        CHECK(draw(5, 6, 1280, xf) == 1);
        CHECK(near_(xf[4], 2.0f * jx / 1280.0f));
        CHECK(near_(xf[5], -2.0f * jy / 720.0f));
        CHECK(xf[0] == 1 && xf[1] == 1);
        seen_x[f] = xf[4]; seen_y[f] = xf[5];
        draw(5, 6, 1280, xf, 1);
        CHECK(xf[4] == 0 && xf[5] == 0);
        draw(7, 8, 1280, xf);
        CHECK(xf[4] == 0 && xf[5] == 0);
        /* encode side: the first draw reading the scene after >= 20 scene draws triggers the run, once */
        const uint32_t tex_scene[2] = { 0, 5 }, tex_other[2] = { 7, 0 };
        for (int k = 0; k < 19; k++) CHECK(rsx_dlss_before_draw(5, tex_other, 2) == 0);
        CHECK(rsx_dlss_before_draw(20, tex_scene, 2) == 0);
        CHECK(rsx_dlss_before_draw(5, tex_other, 2) == 0);
        CHECK(rsx_dlss_before_draw(20, tex_other, 2) == 0);
        CHECK(rsx_dlss_before_draw(20, tex_scene, 2) == 1);
        CHECK(rsx_dlss_before_draw(20, tex_scene, 2) == 0);
        CHECK(rsx_dlss_vk_begin(1280, 720, f & 1, &p) == 1);
        CHECK(p.w == 1280 && p.h == 720 && p.rw == 1280 && p.rh == 720 && p.mode == 0);
        CHECK(near_(p.jx, jx) && near_(p.jy, jy) && near_(p.fjx, jx) && near_(p.fjy, jy));
        CHECK(p.k[32] == 1280 && p.k[33] == 720 && near_(p.k[34], jx) && near_(p.k[35], jy));
        CHECK(p.k[40] == 1280 && p.k[41] == 720 && p.k[42] == (float)(f & 1));
        CHECK(near_(p.sharpness, 0.25f));
        CHECK(p.cam_valid == 1);
        CHECK(p.dt_ms > 0.0f && p.dt_ms <= 100.0f);
        if (f == 0) { CHECK(p.reset == 1); CHECK(p.mv_on == 0); CHECK(p.k[36] == 0); }
        else {
            CHECK(p.reset == 0); CHECK(p.mv_on == 1); CHECK(p.cut == 0); CHECK(p.k[36] == 2.0f);
            const uint32_t pi = ((s_flips - 1) % 8) + 1;
            CHECK(near_(p.k[38], kH2[pi] - 0.5f) && near_(p.k[39], kH3[pi] - 0.5f));
            /* a still camera: last frame's world -> clip x this frame's clip -> world = identity */
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++) {
                    double s = 0;
                    for (int j = 0; j < 4; j++) s += (double)p.k[16 + r * 4 + j] * p.k[j * 4 + c];
                    CHECK(fabs(s - (r == c ? 1.0 : 0.0)) < 1e-3);
                }
        }
        CHECK(p.nearp > 0.0f && p.farp > p.nearp);
        CHECK(near_(p.fov, 2.0f * atanf(1.0f / 1.5f), 1e-3f));
        rsx_dlss_vk_end(&p, 1);
        flip();
    }
    for (int f = 0; f + 8 < 20; f++) CHECK(seen_x[f] == seen_x[f + 8] && seen_y[f] == seen_y[f + 8]);
    for (int f = 0; f + 1 < 8; f++) CHECK(seen_x[f] != seen_x[f + 1] || seen_y[f] != seen_y[f + 1]);

    /* a camera cut (5 m jump): no camera vectors, history reset */
    set_cam(500, 0, 0, 0);
    scene_draws(25);
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 1);
    CHECK(p.cut == 1 && p.reset == 1 && p.mv_on == 0 && p.k[36] == 0);
    rsx_dlss_vk_end(&p, 1);
    flip();
    /* smooth motion after it: vectors again */
    set_cam(501, 0, 0, 0);
    scene_draws(25);
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 1);
    CHECK(p.cut == 0 && p.reset == 0 && p.mv_on == 1);
    {   /* the camera moved 1 m: last frame's world -> clip x this frame's clip -> world is not the identity */
        double off = 0;
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) {
                double s = 0;
                for (int j = 0; j < 4; j++) s += (double)p.k[16 + r * 4 + j] * p.k[j * 4 + c];
                off += fabs(s - (r == c ? 1.0 : 0.0));
            }
        CHECK(off > 0.1);
    }
    /* a failed dispatch: like rsx_dlss_run's, the next frame is drawn as is and the run after it starts a new history */
    rsx_dlss_vk_end(&p, 0);
    flip();
    scene_draws(24);
    CHECK(draw(5, 6, 1280, xf) == 1);
    CHECK(xf[4] == 0 && xf[5] == 0);
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 0);
    flip();
    scene_draws(25);
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 1);
    CHECK(p.reset == 1 && p.mv_on == 0);
    rsx_dlss_vk_end(&p, 1);
    flip();

    /* objects' motion: a depth-writing scene draw gets a block; matched within 3 m of last frame's copy = object */
    float mv[40];
    set_cam(501, 0, 0, 100);
    scene_draws(24);
    draw(5, 6, 1280, xf, 0, 0, 1, 1, 77);
    CHECK(rsx_dlss_take_mv(mv) == 1);
    CHECK(mv[36] == 0.0f);   /* no last-frame copy yet */
    CHECK(mv[32] == 1280 && mv[33] == 720 && mv[34] == 1280 && mv[35] == 720);
    CHECK(rsx_dlss_take_mv(mv) == 0);
    CHECK(rsx_dlss_vk_begin(1280, 720, 1, &p) == 1); rsx_dlss_vk_end(&p, 1);
    flip();
    set_cam(501, 0, 0, 150);
    scene_draws(24);
    draw(5, 6, 1280, xf, 0, 0, 1, 1, 77);
    CHECK(rsx_dlss_take_mv(mv) == 1);
    CHECK(mv[36] == 1.0f);
    draw(7, 8, 1280, xf);
    CHECK(rsx_dlss_take_mv(mv) == 0);
    CHECK(rsx_dlss_vk_begin(1280, 720, 1, &p) == 1); rsx_dlss_vk_end(&p, 1);
    flip();
    set_cam(501, 0, 0, 600);
    scene_draws(24);
    draw(5, 6, 1280, xf, 0, 0, 1, 1, 77);
    CHECK(rsx_dlss_take_mv(mv) == 1);
    CHECK(mv[36] == 0.0f);   /* 4.5 m away: not the same object */
    CHECK(rsx_dlss_vk_begin(1280, 720, 1, &p) == 1); rsx_dlss_vk_end(&p, 1);
    flip();

    /* a frame the upscaler missed: the next frame is drawn unjittered, then the jitter comes back */
    scene_draws(25);
    flip();
    scene_draws(24);
    CHECK(draw(5, 6, 1280, xf) == 1);
    CHECK(xf[4] == 0 && xf[5] == 0);
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 0);
    flip();
    scene_draws(24);
    draw(5, 6, 1280, xf);
    CHECK(xf[4] != 0 || xf[5] != 0);
    /* and the run after a missed frame starts a new history */
    CHECK(rsx_dlss_vk_begin(1280, 720, 0, &p) == 1);
    CHECK(p.reset == 1 && p.mv_on == 0);
    rsx_dlss_vk_end(&p, 1);
    flip();

    /* V1 phase 2: the vector pass as SPIR-V -- the bindings the engine's set layout uses, set 0, the storage formats */
    {
        const char* hl = rsx_dlss_vk_mv_hlsl();
        CHECK(hl != nullptr);
        uint32_t* w = nullptr; char log[2048];
        const uint32_t n = rsx_dlss_vk_cs_spirv(hl, &w, log, sizeof log);
        if (!n) fprintf(stderr, "%s\n", log);
        CHECK(n > 5 && w && w[0] == 0x07230203u);
        std::vector<uint32_t> binds; int set_nonzero = 0, rg16f = 0, r32f = 0, rg32f = 0, lsize = 0;
        for (uint32_t i = 5; n && i < n;) {
            const uint32_t op = w[i] & 0xFFFFu, len = w[i] >> 16;
            if (!len) break;
            if (op == 71 && len >= 4 && w[i + 2] == 33) binds.push_back(w[i + 3]);
            if (op == 71 && len >= 4 && w[i + 2] == 34 && w[i + 3] != 0) set_nonzero++;
            if (op == 25 && len >= 9) { rg16f += w[i + 8] == 7; r32f += w[i + 8] == 3; rg32f += w[i + 8] == 6; }
            if (op == 16 && len >= 6 && w[i + 2] == 17) lsize = w[i + 3] == 8 && w[i + 4] == 8 && w[i + 5] == 1;
            i += len;
        }
        std::vector<uint32_t> want = { R1_FSR_VK_BIND_T + 0, R1_FSR_VK_BIND_T + 4, R1_FSR_VK_BIND_T + 5,
                                       R1_FSR_VK_BIND_U + 0, R1_FSR_VK_BIND_U + 1, R1_FSR_VK_BIND_B };
        for (uint32_t b : want) {
            int c = 0; for (uint32_t x : binds) c += x == b;
            CHECK(c == 1);
        }
        CHECK(binds.size() == want.size());
        CHECK(set_nonzero == 0);
        CHECK(rg16f == 1 && r32f >= 1 && rg32f == 0);
        CHECK(lsize == 1);
        free(w);
        uint32_t* w2 = nullptr;
        CHECK(rsx_dlss_vk_cs_spirv("this is not HLSL", &w2, log, sizeof log) == 0 && log[0] != 0);
    }
    /* V1 merge (OLD v165d) + V14 PORT_MBLUR: one compute pass per scene format, its storage image in that format,
     * the bindings its own set layout declares; the scene's alpha and OLD's blur math in the text */
    {
        const struct { VkFormat f; uint32_t spv; } fm[3] = { { VK_FORMAT_R8G8B8A8_UNORM, 4 },
                                                             { VK_FORMAT_R16G16B16A16_SFLOAT, 2 },
                                                             { VK_FORMAT_R32G32B32A32_SFLOAT, 1 } };
        for (const auto& x : fm) {
            const char* hl = rsx_dlss_vk_merge_hlsl(x.f);
            CHECK(hl != nullptr && rsx_dlss_vk_merge_hlsl(x.f) == hl);
            if (!hl) continue;
            const std::string t = hl;
            CHECK(t.find("dst[id.xy] = float4(c.rgb, a);") != std::string::npos);
            CHECK(t.find("float a = scn.Load(int3(min(int2(p * k.z), qm), 0)).a;") != std::string::npos);
            CHECK(t.find("int2 qm = int2(r.xy) - 1;") < t.find("float a = scn.Load("));
            CHECK(t.find("float2 d = mc * (k.w / k.z);") != std::string::npos);
            CHECK(t.find("mx = k.x * 0.05;") != std::string::npos && t.find("if (len >= 0.75) {") != std::string::npos);
            CHECK(t.find("float w = saturate(length(mt) / max(lc, 1e-6));") != std::string::npos);
            CHECK(t.find("@FMT@") == std::string::npos);
            uint32_t* w = nullptr; char log[2048];
            const uint32_t n = rsx_dlss_vk_cs_spirv(hl, &w, log, sizeof log);
            if (!n) fprintf(stderr, "%s\n", log);
            CHECK(n > 5 && w && w[0] == 0x07230203u);
            std::vector<uint32_t> binds; int storage = 0, fmt_ok = 0, set_nonzero = 0;
            for (uint32_t i = 5; n && i < n;) {
                const uint32_t op = w[i] & 0xFFFFu, len = w[i] >> 16;
                if (!len) break;
                if (op == 71 && len >= 4 && w[i + 2] == 33) binds.push_back(w[i + 3]);
                if (op == 71 && len >= 4 && w[i + 2] == 34 && w[i + 3] != 0) set_nonzero++;
                if (op == 25 && len >= 9 && w[i + 7] == 2) { storage++; fmt_ok += w[i + 8] == x.spv; }
                i += len;
            }
            std::vector<uint32_t> want = { R1_FSR_VK_BIND_T + 0, R1_FSR_VK_BIND_T + 1, R1_FSR_VK_BIND_T + 2,
                                           R1_FSR_VK_BIND_U + 0, R1_FSR_VK_BIND_B };
            for (uint32_t b : want) { int c = 0; for (uint32_t y : binds) c += y == b; CHECK(c == 1); }
            CHECK(binds.size() == want.size() && set_nonzero == 0);
            CHECK(storage == 1 && fmt_ok == 1);
            free(w);
        }
        CHECK(rsx_dlss_vk_merge_hlsl(VK_FORMAT_B8G8R8A8_UNORM) == nullptr);
        CHECK(rsx_dlss_vk_merge_hlsl(VK_FORMAT_R16G16_SFLOAT) == nullptr);
        /* OLD fsr_mblur: atoi, clamped 0..100, unset/empty = 0 */
        CHECK(rsx_dlss_vk_mblur_of(nullptr) == 0 && rsx_dlss_vk_mblur_of("") == 0);
        CHECK(rsx_dlss_vk_mblur_of("35") == 35 && rsx_dlss_vk_mblur_of("250") == 100 && rsx_dlss_vk_mblur_of("-5") == 0);
        CHECK(rsx_dlss_vk_mblur_of("40abc") == 40 && rsx_dlss_vk_mblur_of("abc") == 0);
        const char* ea = getenv("RFOM_FSR_ALPHA");
        CHECK(rsx_dlss_vk_keep_alpha() == !(ea && *ea == '0'));
        const char* em = getenv("PORT_MBLUR");
        CHECK(rsx_dlss_vk_mblur() == rsx_dlss_vk_mblur_of(em));
    }
    /* V1 phase 4: the objects' motion pass, the D3D12 engine's kMvPS as a Vulkan fragment shader; its block at the
     * engine's fragment-constant binding (set 0), the rest of the text unchanged */
    {
        const char* hl = rsx_dlss_vk_objmv_hlsl();
        CHECK(hl != nullptr);
        uint32_t* w = nullptr; char log[2048];
        const uint32_t n = hl ? rsx_dlss_vk_ps_spirv(hl, &w, log, sizeof log) : 0;
        if (!n) fprintf(stderr, "%s\n", log);
        CHECK(n > 5 && w && w[0] == 0x07230203u);
        std::vector<uint32_t> binds; int set_nonzero = 0, frag = 0, comp = 0;
        for (uint32_t i = 5; n && i < n;) {
            const uint32_t op = w[i] & 0xFFFFu, len = w[i] >> 16;
            if (!len) break;
            if (op == 71 && len >= 4 && w[i + 2] == 33) binds.push_back(w[i + 3]);
            if (op == 71 && len >= 4 && w[i + 2] == 34 && w[i + 3] != 0) set_nonzero++;
            if (op == 15 && len >= 3) { frag += w[i + 1] == 4; comp += w[i + 1] == 5; }
            i += len;
        }
        CHECK(binds.size() == 1 && binds[0] == 1u);   /* RSX_SPV_BIND_FS_CB (rsx_shader_spirv.h) */
        CHECK(set_nonzero == 0 && frag == 1 && comp == 0);
        free(w);
        uint32_t* w2 = nullptr;
        CHECK(rsx_dlss_vk_ps_spirv("this is not HLSL", &w2, log, sizeof log) == 0 && log[0] != 0);
        /* the block is the 40 floats rsx_dlss_take_mv fills */
        CHECK(R1_FSR_VK_MV_CB_BYTES == 40 * sizeof(float));
#ifdef R1_D3D12_ENGINE
        FILE* f = fopen(R1_D3D12_ENGINE, "rb");
        CHECK(f != nullptr);
        std::string src, lit;
        if (f) { char b[65536]; size_t r; while ((r = fread(b, 1, sizeof b, f)) > 0) src.append(b, r); fclose(f); }
        size_t at = src.find("static const char kMvPS[] =");
        CHECK(at != std::string::npos);
        const size_t end = at == std::string::npos ? at : src.find(";\n", at) < src.find(";\r\n", at) ? src.find(";\n", at) : src.find(";\r\n", at);
        for (size_t i = at; at != std::string::npos && i < end; i++) {
            if (src[i] != '"') continue;
            for (i++; i < end && src[i] != '"'; i++) {
                if (src[i] == '\\' && src[i + 1] == 'n') { lit += '\n'; i++; }
                else if (src[i] == '\\') { lit += src[i + 1]; i++; }
                else lit += src[i];
            }
        }
        const std::string vk = hl ? hl : "";
        CHECK(!lit.empty() && lit.compare(0, 31, "cbuffer M : register(b1) { floa") == 0);
        CHECK(vk.compare(0, 38, "[[vk::binding(1, 0)]] cbuffer M { floa") == 0);
        CHECK(lit.find('\n') != std::string::npos && vk.find('\n') != std::string::npos &&
              lit.substr(lit.find('\n')) == vk.substr(vk.find('\n')));
        CHECK(lit.substr(lit.find('{'), lit.find('\n') - lit.find('{')) == vk.substr(vk.find('{'), vk.find('\n') - vk.find('{')));
#endif
    }
    /* the D3D12 path's FSR create flags and dispatch fields */
    CHECK(r1_fsr_vk_create_flags() == (uint32_t)(FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE |
                                                 FFX_UPSCALE_ENABLE_DEPTH_INFINITE));
    {
        rsx_dlss_vk_plan q; memset(&q, 0, sizeof q);
        q.w = 1280; q.h = 720; q.rw = 1280; q.rh = 720; q.fjx = 0.25f; q.fjy = -0.375f; q.sharpness = 0.25f;
        q.dt_ms = 16.5f; q.reset = 1; q.nearp = 10.0f; q.farp = 50000.0f; q.fov = 1.1f;
        ffxDispatchDescUpscale d; memset(&d, 0, sizeof d);
        r1_fsr_vk_fill_dispatch(&q, &d);
        CHECK(d.jitterOffset.x == 0.25f && d.jitterOffset.y == -0.375f);
        CHECK(d.motionVectorScale.x == 1.0f && d.motionVectorScale.y == 1.0f);
        CHECK(d.renderSize.width == 1280 && d.renderSize.height == 720 && d.upscaleSize.width == 1280 && d.upscaleSize.height == 720);
        CHECK(d.enableSharpening == true && d.sharpness == 0.25f);
        CHECK(d.frameTimeDelta == 16.5f && d.preExposure == 1.0f && d.reset == true);
        CHECK(d.cameraNear == 10.0f && d.cameraFar == 50000.0f && d.cameraFovAngleVertical == 1.1f);
        CHECK(d.viewSpaceToMetersFactor == 0.01f && d.flags == FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB);
        q.sharpness = 0.0f; q.reset = 0; q.rw = 640; q.rh = 360;
        r1_fsr_vk_fill_dispatch(&q, &d);
        CHECK(d.enableSharpening == false && d.reset == false && d.renderSize.width == 640 && d.renderSize.height == 360);
    }
#ifdef R1_GEN_ENCODE
    /* the engine hooks: FSR's device features only when configured, the GPU half and its shutdown compiled in */
    {
        FILE* f = fopen(R1_GEN_ENCODE, "rb");
        CHECK(f != nullptr);
        std::string e;
        if (f) { char b[65536]; size_t r; while ((r = fread(b, 1, sizeof b, f)) > 0) e.append(b, r); fclose(f); }
        auto has = [&](const char* t) { return e.find(t) != std::string::npos; };
        CHECK(has("const char* dext[9];"));
        CHECK(has("s_r1_fsr_want = rsx_dlss_vk_wanted();"));
        CHECK(has("if (s_r1_fsr_want) {   /* V1: what FSR 3.1's Vulkan backend uses"));
        CHECK(has("e11.pNext = e2.pNext; e2.pNext = &e11;"));
        CHECK(has("s_r1_fsr_dev = f2.features.shaderStorageImageExtendedFormats ? 1 : 0;"));
        CHECK(has("r1_fsr_vk_shutdown();   /* V1 */"));
        CHECK(has("r1_fsr_vk_gpu.inc"));
        const size_t want = e.find("s_r1_fsr_want = rsx_dlss_vk_wanted();"), feat = e.find("if (s_r1_fsr_want) {   /* V1: what"),
                     dev = e.find("vkCreateDevice(s_phys, &dci");
        CHECK(want < feat && feat < dev && dev != std::string::npos);
        /* phase 3: ready once the device is made with FSR's features; the run before the first draw that reads the
         * finished scene, inside the record loop ahead of the draw's own encode */
        const size_t rdy = e.find("if (s_r1_fsr_want && s_r1_fsr_dev) rsx_dlss_vk_ready(s_scale);");
        CHECK(rdy != std::string::npos && rdy > dev && e.find("VK_DEVICE_FNS(VK_LOAD_D)", dev) > rdy);
        const size_t loop = e.find("static void eng_encode_records(void)"), note = e.find("eng_snap_channels_note_write(r);", loop),
                     hook = e.find("if (r->kind == ENG_REC_DRAW && rsx_dlss_active()) {   /* V1", loop),
                     bd = e.find("rsx_dlss_before_draw(r1_rto ? (u32)(r1_rto - s_obj) + 1 : 0, r1_tex, RSX_BE_MAX_TEXTURES)", loop),
                     run = e.find("r1_fsr_vk_run(rsx_dlss_scene_color(), rsx_dlss_scene_depth(), r1_fsr_vk_mv_take());", loop),
                     sw = e.find("switch (r->kind) {", loop), draw = e.find("eng_encode_draw(r);", loop);
        CHECK(loop != std::string::npos && note < hook && hook < bd && bd < run && run < sw && sw < draw && draw != std::string::npos);
        CHECK(has("r1_tex[t] = o ? (u32)(o - s_obj) + 1 : 0;"));
        /* phase 4: the record keeps its motion block; the second draw right after the draw's own encode; the run told
         * whether one happened this frame */
        CHECK(has("eng_encode_draw(r); if (r->r1_mv && rsx_dlss_active()) r1_fsr_vk_mv_draw(r);   /* V1 */"));
        CHECK(has("r1_fsr_vk_run(rsx_dlss_scene_color(), rsx_dlss_scene_depth(), r1_fsr_vk_mv_take());"));
        CHECK(!has("r1_fsr_vk_run(rsx_dlss_scene_color(), rsx_dlss_scene_depth(), 0);"));
        CHECK(has("rsx_dlss.h\""));
    }
#endif
#ifdef R1_FSR_GPU
    /* phase 4, the GPU half: the second draw tests EQUAL against the draw's own depth and writes only the vectors; the
     * target is cleared by the frame's first such draw; the run counts them only at the scene target's size */
    {
        FILE* f = fopen(R1_FSR_GPU, "rb");
        CHECK(f != nullptr);
        std::string e;
        if (f) { char b[65536]; size_t r; while ((r = fread(b, 1, sizeof b, f)) > 0) e.append(b, r); fclose(f); }
        auto has = [&](const char* t) { return e.find(t) != std::string::npos; };
        CHECK(has("t.rs.depth_test = 1; t.rs.depth_write = 0; t.rs.depth_func = 0x0202u;   /* EQUAL */"));
        CHECK(has("t.rt_count = 1; t.rt_fmt = VK_FORMAT_R16G16_SFLOAT; t.no_depth = 0;"));
        CHECK(has("if (c0->ms_img || z->ms_img || r->depth_bias != 0.0f || r->depth_slope != 0.0f) return;"));
        CHECK(has("if (c0 != eng_owner(rsx_dlss_scene_color())) return;"));
        const size_t mk = e.find("EngObj* mvo = r1_fsr_vk_mvo(c0->w, c0->h, !s_r1f.mv_live);"), live = e.find("s_r1f.mv_live = 1;");
        CHECK(mk != std::string::npos && live != std::string::npos && mk < live);
        CHECK(has("if (!m || m->w != c->w || m->h != c->h) objmv_drawn = 0;"));
        CHECK(has("const int d = s_r1f.mv_live;") && has("s_r1f.mv_live = 0;\r\n    return d;") + has("s_r1f.mv_live = 0;\n    return d;") == 1);
        CHECK(has("vkCmdSetDepthBias(s_cmd, 0.0f, 0.0f, 0.0f);"));
        /* the merge: after FSR, before the copy back; the copy takes the merge's image, FSR's when it did not run */
        const size_t fx = e.find("const int ok = rsx_dlss_vk_ffx_dispatch("),
                     mg = e.find("EngObj* back = ok ? r1_fsr_vk_merge(out, in, mv, &p) : NULL;"),
                     cp = e.find("r1_fsr_vk_copy(back, c, p.w, p.h);");
        CHECK(fx != std::string::npos && mg != std::string::npos && cp != std::string::npos && fx < mg && mg < cp);
        CHECK(has("if (!back) back = out;") && !has("r1_fsr_vk_copy(out, c, p.w, p.h);"));
        CHECK(has("const int mbl = p->reset ? 0 : rsx_dlss_vk_mblur();") && has("if (!keep && !mbl) return NULL;"));
        CHECK(has("{ VK_NULL_HANDLE, in->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },"));
        CHECK(has("memset(&s_r1m, 0, sizeof s_r1m);"));
    }
#endif
#ifdef R1_GEN_ENGINE
    {
        FILE* f = fopen(R1_GEN_ENGINE, "rb");
        CHECK(f != nullptr);
        std::string e;
        if (f) { char b[65536]; size_t r; while ((r = fread(b, 1, sizeof b, f)) > 0) e.append(b, r); fclose(f); }
        auto cnt = [&](const char* t) { int c = 0; for (size_t p = e.find(t); p != std::string::npos; p = e.find(t, p + 1)) c++; return c; };
        CHECK(cnt("u32 r1_mv, r1_mv_off;   /* V1 */") == 1);
        CHECK(cnt("r->vis = s_vis_cur; r1_fsr_vk_record_mv(r);   /* V1 */") == 2);
        CHECK(cnt("if (rsx_dlss_take_mv(b) && eng_stage_copy(b, sizeof b, &r->r1_mv_off)) r->r1_mv = 1;") == 1);
        const size_t rec = e.find("static void r1_fsr_vk_record_mv(EngRecord* r)"), d0 = e.find("static void eng_draw(void* user"),
                     d1 = e.find("static void eng_draw_buffer(void* user");
        CHECK(rec != std::string::npos && rec < d0 && d0 < d1 && d1 != std::string::npos);
    }
#endif
    if (!fails) printf("r1_fsr_vk: ok\n");
    return fails ? 1 : 0;
}
