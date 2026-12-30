/* V1 (r1_fsr_vk.h): the Vulkan engine's entry points, appended to a generated copy of CE's rsx_dlss.cpp so they share
 * its record-side state (scene target, jitter phase, camera votes, history). The CPU half mirrors rsx_dlss_run; the
 * GPU half (vector pass, FSR dispatch, copy back) is the Vulkan engine's. */
#include "r1_fsr_vk.h"

namespace {
/* OLD rsx_fsr.inc fsr_jitter: 8 phases at 1x, 8 x (output / render)^2 when upscaling, 8..72 */
uint32_t r1_fsr_phases(float r)
{
    const float f = r > 0.0f && r <= 1.0f ? r : 1.0f;
    uint32_t ph = (uint32_t)(8.0f / (f * f) + 0.5f);
    return ph < 8u ? 8u : ph > 72u ? 72u : ph;
}
}

extern "C" {

uint32_t rsx_dlss_vk_phases(float ratio) { return r1_fsr_phases(ratio); }

int rsx_dlss_vk_ready(float host_scale)
{
    cfg_load();
    if (!g.mode || s_failed) return 0;
    if (s_ffx_ok) return 1;
    if (!g.backend) {   /* OLD: DLAA without its DLL falls back to FSR; the Vulkan engine has FSR only */
        fprintf(stderr, "[FSR] Vulkan engine: no DLSS path -- FSR instead%c", NL);
        g.backend = 1;
    }
    s_jphases = r1_fsr_phases(ratio_of(g.up));
    s_host_scale = host_scale > 0.0f ? host_scale : 1.0f;
    s_ffx_ok = 1;
    fprintf(stderr, "[FSR] Vulkan ready: %s, jitter %s (%u phases), motion vectors %s, sharpening %.2f%c", kFsrName[g.up],
            g.jitter ? "on" : "off", s_jphases, g.mv ? "on" : "off", g.fsr_sharp, NL);
    return 1;
}

int rsx_dlss_vk_begin(uint32_t w, uint32_t h, int objmv_drawn, rsx_dlss_vk_plan* p)
{
    s_ran = 0;
    if (!p || !rsx_dlss_active() || !w || !h) return 0;
    memset(p, 0, sizeof *p);
    /* a frame drawn without jitter (the upscaler missed the frame before): shown as drawn, the next one is jittered */
    if (!s_steady) { s_ran_frame = 1; s_hist_ok = 0; return 0; }
    const float r = ratio_of(g.up);
    const uint32_t rw = r < 1.0f ? (uint32_t)lrintf((float)w * r) : w, rh = r < 1.0f ? (uint32_t)lrintf((float)h * r) : h;
    if (s_scene.w) s_host_scale = (float)w / (float)s_scene.w;
    p->w = w; p->h = h; p->rw = rw; p->rh = rh; p->mode = rw < w ? g.up : 0;
    float jx = 0, jy = 0;
    if (g.jitter) jitter_px(s_jidx, &jx, &jy);
    const Cam cam = cam_current();
    float* k = p->k;
    int mv_on = 0, cut = 0;
    if (g.mv && cam.valid && s_cam_prev.valid && s_hist_ok) {
        float inv[16];
        float e0[3] = {0, 0, 0}, e1[3] = {0, 0, 0}, nn = 0, ff = 0, fv = 0;
        cam_planes(cam, &nn, &ff, &fv, e0); cam_planes(s_cam_prev, &nn, &ff, &fv, e1);
        const float dx = e0[0] - e1[0], dy = e0[1] - e1[1], dz = e0[2] - e1[2];
        const float* a = cam.m + 12; const float* b = s_cam_prev.m + 12;
        const float la = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lb = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        const float cosang = (la > 0 && lb > 0) ? (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb) : 0.0f;
        const float dp = sqrtf(dx * dx + dy * dy + dz * dz);
        const float da = acosf(cosang > 1.0f ? 1.0f : cosang < -1.0f ? -1.0f : cosang) * 57.29578f;
        if (!(dp == dp) || !(da == da) || dp > 20.0f + 10.0f * s_cam_dp || da > 3.0f + 5.0f * s_cam_da) cut = 1;
        s_cam_dp = cut ? 0.0f : dp; s_cam_da = cut ? 0.0f : da;
        if (!cut && invert4(cam.m, inv)) { memcpy(k, inv, 64); memcpy(k + 16, s_cam_prev.m, 64); mv_on = 1; }
    }
    k[32] = (float)rw; k[33] = (float)rh; k[34] = jx; k[35] = jy;
    k[36] = mv_on ? (g.mvfix ? 2.0f : 1.0f) : 0.0f; k[37] = (float)g.debug_mv; k[38] = s_prev_jx; k[39] = s_prev_jy;
    k[40] = (float)w; k[41] = (float)h;
    k[42] = objmv_drawn ? 1.0f : 0.0f;
    p->jx = jx; p->jy = jy; p->fjx = g.jsign * jx; p->fjy = g.jsign * jy;
    p->mv_on = mv_on; p->cut = cut;
    p->reset = (s_hist_ok && !cut) ? 0 : 1;
    if (p->reset && g.log) fprintf(stderr, "[FSR] frame %u: history reset (%s)%c", s_rec_frame, cut ? "camera cut" : "no history", NL);
    static double t0 = 0;
    const double t = now_ms();
    float dt_ms = t0 > 0 ? (float)(t - t0) : 16.7f;
    if (dt_ms > 100.0f) dt_ms = 100.0f;
    t0 = t;
    p->dt_ms = dt_ms;
    float nearp = 20.0f, farp = 1e7f, fov = 1.0f, eye[3] = {0, 0, 0};
    if (cam.valid) cam_planes(cam, &nearp, &farp, &fov, eye);
    p->nearp = nearp; p->farp = farp; p->fov = fov;
    p->sharpness = g.fsr_sharp;
    p->cam_valid = cam.valid;
    s_run_cam = cam;
    return 1;
}

void rsx_dlss_vk_end(const rsx_dlss_vk_plan* p, int ok)
{
    if (!p) return;
    if (!ok) { s_hist_ok = 0; return; }   /* the scene target stays as drawn; the next run starts a new history */
    s_prev_jx = p->jx; s_prev_jy = p->jy;
    s_last_reset = p->reset; s_last_dt = p->dt_ms;
    s_cam_prev = s_run_cam;
    s_hist_ok = 1;
    s_ran = 1; s_ran_frame = 1; s_run_jx = p->jx; s_run_jy = p->jy; s_run_rw = p->rw; s_run_rh = p->rh;
    { static int n = 0; if (n++ == 0) fprintf(stderr, "[FSR] first %s frame on Vulkan (%u scene draws, %ux%u -> %ux%u, camera %s)%c",
                                              kFsrName[p->mode], s_enc_scene_draws, p->rw, p->rh, p->w, p->h,
                                              p->cam_valid ? "found" : "NOT found", NL); }
}

}
