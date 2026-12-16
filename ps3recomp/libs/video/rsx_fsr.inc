/* ===========================================================================
 * Resistance port (v165): AMD FSR 3.1 temporal upscaler, NATIVE AA mode.
 *
 * RSX_FSR=1 turns it on (default 0). Needs amd_fidelityfx_loader_dx12.dll and
 * amd_fidelityfx_upscaler_dx12.dll beside the exe (AMD FidelityFX SDK, MIT /
 * AMD redistributable licence); without them it logs once and stays off.
 *
 * What FSR needs and where it comes from here:
 *   colour   the game's scene surface (the display-sized offscreen colour
 *            target most draws go to -- 0x740000 in Fall of Man), just before
 *            the first draw that samples it (the post / HUD composite).
 *   jitter   a sub-pixel Halton offset added to every scene draw's viewport
 *            offset (vp_posoffset.xy), i.e. to clip space, at record time.
 *   depth +  a separate pass that re-runs this frame's opaque scene draws
 *   motion   with a vertex-shader variant that evaluates the guest transform
 *            twice -- once with this draw's constants, once with the SAME
 *            draw's constants from the previous frame (matched by program,
 *            mesh, texture and occurrence order) -- and writes the screen-space
 *            difference (R16G16F) plus depth (R32F), depth-tested LESS_EQUAL
 *            against the scene's own depth so only visible surfaces write.
 *            Skinned characters and moving props get real motion this way:
 *            their bone / world matrices are vertex constants on RSX.
 * The result is copied back over the scene surface, so everything after it
 * (bloom, colour grade, HUD) is untouched and un-jittered.
 * RSX_FSR_SHARP=<0..1> (default 0.25): FSR's RCAS sharpening.
 * RSX_FSR_DEBUG=1: FSR API validation messages to the log.
 * RSX_DLSS_OBJMV=0|1|2 (all upscalers, default 1): 1 = per-object motion as above,
 *            and a draw with no previous-frame match gets CAMERA motion (its own
 *            per-instance rows, last frame's shared camera rows) instead of none;
 *            0 = camera motion only for every draw (A/B); 2 = old behaviour
 *            (unmatched draws still). Record side only: no shader / PSO change.
 * RSX_AA_UV_JITTER=0|1 (default 1): log jittered scene draws that sample an
 *            un-jittered screen-sized buffer ([AAUV], see fsr_uvjit_check).
 * RSX_FSR_GPUTIME=1 (default 0): GPU ms of the motion pass and the upscaler in
 *            the stats/600 log line, which also reports the record-side CPU cost.
 *
 * RSX_FSR=2: NVIDIA DLAA (DLSS at native resolution) instead of FSR, on the same
 * colour / depth / motion / jitter inputs. NVIDIA code lives only in
 * rfom_dlss.dll (project/rfom_dlss.cpp) + nvngx_dlss.dll beside the exe; if either
 * is missing or the GPU can't run DLSS it falls back to FSR 3.1.
 * RSX_DLSS_PRESET=<letter or n>: NGX render preset. Empty / 0 / auto = NVIDIA default; E (5), F (6) =
 * CNN models (deprecated by NVIDIA, still accepted by the 310.x DLL); J (10), K (11), L (12), M (13) =
 * transformer models. Anything else (removed A-D, the "do not use" G/H/I/N/O, junk) -> default + a log line.
 * RSX_DLSS_JITTER_SIGN=-1: negate the jitter passed to DLSS (diagnostic).
 *
 * RSX_FSR=3: Intel XeSS (XeSS-SR, xessD3D12* from libxess.dll beside the exe, any
 * GPU: XMX on Intel Arc, DP4a elsewhere) on the same inputs. The preset follows
 * the render share (RSX_UPSCALE): native = XeSS AA, 77% Ultra Quality Plus, 67%
 * Ultra Quality, 58% Quality, 50% Balanced, 43% Performance, 33% Ultra
 * Performance (XeSS 1.3+ ratios; the first preset whose input range holds the
 * render size). RSX_XESS_QUALITY=aa|uqp|uq|q|b|p|up (or 100..106) forces one when
 * the render size fits it. No libxess.dll / no context -> FSR 3.1.
 * RSX_XESS_JITTER_SIGN=-1: negate the jitter passed to XeSS (diagnostic).
 *
 * Exact camera motion (all upscalers; "[DLSS] camera/600:" log line):
 * RFOM_DLSS_CAM=exact|fallback (default exact): pixels no replayed draw wrote
 *            (sky, depth-test-off draws, unmatched draws) get camera motion from
 *            M = prevVP * inverse(curVP), solved on the CPU by evaluating the
 *            game's own vertex program for static exact-instance draws (rsx_vp_cpu.h)
 *            and voting; fallback = the old zero motion / depth 1 there.
 * RFOM_DLSS_CAM_N=<2..16> (default 8): candidate draws per frame for the solve.
 * RFOM_DLSS_CUT=0|1 (default 1): reset the upscaler history when M shows a cut.
 * RFOM_DLSS_MV_ZOFF=0|1 (default 1): replay depth-test-off opaque draws too.
 * RFOM_DLSS_SNAP=0|1 (default 1): snap the render share so w*u, h*u are whole pixels.
 *
 * Per-object motion for draws that would get the camera's only (fsr_rematch; "[DLSS] object motion/600:" line):
 * RSX_DLSS_MV_REMATCH=0|1 (default 1): ambiguous nearest matches re-matched by screen position, not dropped.
 * RSX_DLSS_MV_VIEWLOCK=0|1 (default 1): ...and near-eye draws (weapon, arms -- skinned too) may pick the draw that
 *            stayed on screen. RSX_DLSS_MV_LOOSE=0|1 (default 1): a draw whose material changed since last frame
 *            is matched by program + mesh. All three change only which previous-frame draw a draw is paired with.
 * =========================================================================*/
#include <stdbool.h>
#include "rsx_vp_cpu.h"   /* RFOM_DLSS_CAM: CPU evaluation of the vertex program's position */
#include "port_dlss_quality.h"   /* PORT_DLSS_BIAS_MASK / PORT_DLSS_RESET_CUTS / PORT_DLSS_RESET_HITCH_MS */
#if __has_include("../../../tools/xess/inc/xess/xess_d3d12.h")
#define XESS_TYPES_ONLY 1
#include "../../../tools/xess/inc/xess/xess_d3d12.h"
#define RSX_HAVE_XESS 1
#else
#define RSX_HAVE_XESS 0
#endif
/* AMD FidelityFX SDK 2.3.0 API headers (MIT), vendored unmodified in ps3recomp/third_party/FidelityFX-SDK-2.3.0;
 * the same version as the DLLs in tools\ffx_bin. The dx12 header's C++-only helpers are behind __cplusplus. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-pragmas"
#include "../../third_party/FidelityFX-SDK-2.3.0/api/include/ffx_api.h"
#include "../../third_party/FidelityFX-SDK-2.3.0/api/include/ffx_api_types.h"
#include "../../third_party/FidelityFX-SDK-2.3.0/api/include/dx12/ffx_api_dx12.h"
#include "../../third_party/FidelityFX-SDK-2.3.0/upscalers/include/ffx_upscale.h"
#pragma clang diagnostic pop

#define FSR_RING 8u   /* v184: 4 -> 8. The record thread ran far enough ahead of the GPU to
                       * rewrite a history slot the GPU had not read yet: a still
                       * camera got 40% of the screen with garbage motion (floor
                       * pixels all "coming from" one spot, the gun moving 1400 px)
                       * = the FSR flicker. Plus a lead cap, see FSR_LEAD. */
#define FSR_LEAD 4u   /* record may be at most this many frames ahead of the last FSR dispatch */
/* v189: 3072 -> up to 8192. Fields of grass are 5000+ scene draws; every draw past
 * the limit got no motion, so whole patches of grass and trees smeared whenever
 * enough of them were on screen ("only at some angles"). The buffer is
 * FSR_RING x slots x 8.4 KB (550 MB of upload memory at 8192); if that can't be
 * had it steps down. RSX_FSR_SLOTS caps it. */
#define FSR_HIST_SLOTS  8192u
static u32 s_fsr_slots = FSR_HIST_SLOTS;   /* what was actually allocated */
#define FSR_HIST_STRIDE 8448u            /* vp_c[512] + posscale/posoffset/branch = 8240 B, 256-aligned */
#define FSR_MAP_N       32768u           /* power of two (v189: 8192 -> 32768 with the slots) */

int fsr_mode(void)
{
    static int m = -1;
    if (m < 0) { const char* e = getenv("RSX_FSR"); m = e ? atoi(e) : 0; if (m < 0) m = 0;
                 if (m) fprintf(stderr, "[FSR] requested (mode %d: native AA%s)%c", m, m == 2 ? ", NVIDIA DLAA" : m == 3 ? ", Intel XeSS" : "", 10); }
    return m;
}
/* Upscaling (RSX_UPSCALE=<0.33..1>, FSR or DLSS): the scene draws go into the
 * top-left render_w x render_h corner of the scene surface and its depth (viewport
 * scaled, nothing reallocated), the upscaler reads that corner and writes the
 * full-size result, which replaces the whole surface before the post / HUD passes
 * read it. Screen-position (WPOS) lookups made during the scene stay inside the
 * corner because WPOS is still divided by the normal resolution scale. */
static volatile float g_up_frac = 1.0f;   /* share of the surface the scene renders to (1 = native AA) */
static float up_cfg(void)
{
    static float v = -1.0f;
    if (v < 0.0f) {
        const char* e = getenv("RSX_UPSCALE");
        v = e ? (float)atof(e) : 1.0f;
        if (!(v > 0.0f) || v > 1.0f) v = 1.0f;
        if (v < 0.33f) v = 0.33f;
    }
    return v;
}
/* RSX_DYN_RES=1 (default off; launcher "Dynamic resolution"): the upscaler's render share follows the GPU load. The
 * scene already renders into a corner of its surface and the upscaler reads that corner, so a step only moves the
 * corner: no surface, shader or pipeline is rebuilt and DLSS / FSR / XeSS keep their history (DLSS through
 * rfom_dlss_subrect, its feature made for the configured share; XeSS while its preset's input range holds the size).
 * Needs an upscaler (RSX_FSR 1-3); without one it stays off. Signal: GPU busy time per frame from the timestamps
 * (the [gputime] ones, on with RSX_DYN_RES), over ~1.5 s windows. GPU bound = busy >= 85% of the frame time, above 90%
 * of the budget, and under 95% of the frame-rate target; two such windows step down one level. Headroom = busy under
 * 70% of the budget and the predicted time one level up (only the scene and motion passes grow with the share; the
 * upscaler works at the output size) under 90%: RSX_DYN_RES_UP windows of it (3; doubled up to 32 when a step up is
 * undone within 15 s, back to 3 after 60 s without a change) step up, never above the configured share.
 * Target: the frame-rate setting, at most the refresh rate (/ frames generated per frame) and at most
 * RSX_DYN_RES_MAX_FPS (default 72, 0 = no cap): an uncapped 240 setting does not shrink the budget to 4 ms.
 * Windows with a frame gap over 250 ms (loading), under 10 frames, a switch, or the front end in them do not vote.
 * Levels: 100, 87.5, 75, 62.5, 50 ... % of the configured share, down to RSX_DYN_RES_FLOOR (0.25-0.95, default 0.75)
 * and never under a 33% share. RSX_DYN_RES=2: the GPU over 105% of the budget counts as bound even when the CPU side
 * is the longer one. No effect stages as in Resistance 3: Fall of Man's offscreen effect / shadow passes are ~0.05 ms a
 * frame. "[dynres]" lines in run.log. */
static volatile float g_up_next = 1.0f;   /* render thread's pick; the FIFO thread applies it between frames */
static float s_up_base;                   /* render thread: the configured share (snapped), what DLSS is made for */
static int dynres_on(void) { return dynres_env() && fsr_mode() > 0; }
static struct {
    int init, n, idx, skip, down, up, up_need;
    float lv[8];
    u32 frames;
    ULONGLONG t0, last_change, last_up;
    LARGE_INTEGER prev;
} s_dyn;
static float dynres_tick(float base, u32 ow, u32 oh)
{
    if (!dynres_on()) return 1.0f;
    const ULONGLONG now = GetTickCount64();
    LARGE_INTEGER qn, qf; QueryPerformanceCounter(&qn); QueryPerformanceFrequency(&qf);
    if (!s_dyn.init) {
        s_dyn.init = 1;
        float fl = 0.75f;
        { const char* e = getenv("RSX_DYN_RES_FLOOR"); if (e && *e) { const float v = (float)atof(e); if (v >= 0.25f && v <= 0.95f) fl = v; } }
        static const float steps[8] = { 1.0f, 0.875f, 0.75f, 0.625f, 0.5f, 0.375f, 0.25f, 0.0f };
        for (int i = 0; i < 7; i++)
            if (steps[i] >= fl - 1e-4f && (i == 0 || (base < 0.999f && base * steps[i] >= 0.33f - 1e-4f))) s_dyn.lv[s_dyn.n++] = steps[i];
        { const char* e = getenv("RSX_DYN_RES_UP"); s_dyn.up_need = e && atoi(e) >= 1 ? atoi(e) : 3; if (s_dyn.up_need > 32) s_dyn.up_need = 32; }
        char b[128]; int k = 0;
        for (int i = 0; i < s_dyn.n && k < (int)sizeof b - 12; i++) k += snprintf(b + k, sizeof b - k, "%s%.1f", i ? " / " : "", base * s_dyn.lv[i] * 100.0f);
        if (s_dyn.n < 2) fprintf(stderr, "[dynres] off: no level under the configured render share (%.1f%%, floor %.2f, at least 33%%)%c", base * 100.0f, fl, 10);
        else fprintf(stderr, "[dynres] on: the render share follows the GPU load, levels %s %% of output (floor %.2f of the configured share)%c", b, fl, 10);
        s_dyn.t0 = s_dyn.last_change = s_dyn.last_up = now;
        s_dyn.prev = qn;
        s_gpt_dyn_busy = s_gpt_dyn_scene = 0.0; s_gpt_dyn_n = 0;
    }
    if (s_dyn.n < 2) return 1.0f;
    const double gap = (double)(qn.QuadPart - s_dyn.prev.QuadPart) * 1000.0 / (double)qf.QuadPart;
    s_dyn.prev = qn;
    if (gap > 250.0 || !rfom_pacing_limiter_live()) s_dyn.skip = 1;   /* loading, front end */
    s_dyn.frames++;
    const double el = (double)(now - s_dyn.t0);
    if (el < 1500.0) return s_dyn.lv[s_dyn.idx];
    const u32 frames = s_dyn.frames, tn = s_gpt_dyn_n;
    const double busy = tn ? s_gpt_dyn_busy / tn : 0.0, scene = tn ? s_gpt_dyn_scene / tn : 0.0;
    s_gpt_dyn_busy = s_gpt_dyn_scene = 0.0; s_gpt_dyn_n = 0;
    s_dyn.frames = 0; s_dyn.t0 = now;
    if (s_dyn.skip || frames < 10 || tn < frames / 2u) {
        s_dyn.skip = 0; s_dyn.down = s_dyn.up = 0;
        return s_dyn.lv[s_dyn.idx];
    }
    { const char* e = getenv("RSX_DYN_RES_UP"); const int u0 = e && atoi(e) >= 1 ? atoi(e) : 3;
      if (s_dyn.up_need > u0 && now - s_dyn.last_change > 60000u) s_dyn.up_need = u0; }
    double target = rfom_fps_target();
    if (!(target > 1.0)) target = 30.0;   /* RFOM_FPS=orig: the game's own 30 */
    { const double hz = pds_hz(); if (hz > 20.0) { const double t = hz / (double)fg_out_mult(); if (t < target) target = t; } }
    { static double cap = -1.0;
      if (cap < 0.0) { const char* e = getenv("RSX_DYN_RES_MAX_FPS"); cap = e && *e ? atof(e) : 72.0; if (!(cap >= 0.0)) cap = 72.0; }
      if (cap > 1.0 && target > cap) target = cap; }
    const double budget = 1000.0 / target, wall = el / frames, fps = 1000.0 / wall;
    static int over = -1; if (over < 0) { const char* e = getenv("RSX_DYN_RES"); over = e && atoi(e) == 2; }
    const int bound = (busy >= 0.85 * wall || (over && busy > 1.05 * budget)) && busy > 0.9 * budget && fps < 0.95 * target;
    int headroom = 0;
    if (s_dyn.idx > 0) {
        const double r = (double)s_dyn.lv[s_dyn.idx - 1] / (double)s_dyn.lv[s_dyn.idx];
        headroom = busy < 0.7 * budget && busy - scene + scene * r * r < 0.9 * budget;
    }
    s_dyn.down = bound ? s_dyn.down + 1 : 0;
    s_dyn.up = headroom ? s_dyn.up + 1 : 0;
    int next = s_dyn.idx;
    if (s_dyn.down >= 2 && s_dyn.idx + 1 < s_dyn.n) {
        next = s_dyn.idx + 1;
        if (now - s_dyn.last_up < 15000u) { s_dyn.up_need *= 2; if (s_dyn.up_need > 32) s_dyn.up_need = 32; }   /* the last step up did not hold */
    } else if (s_dyn.up >= s_dyn.up_need && s_dyn.idx > 0) {
        next = s_dyn.idx - 1;
        s_dyn.last_up = now;
    }
    if (next != s_dyn.idx) {
        const float a = base * s_dyn.lv[s_dyn.idx], b = base * s_dyn.lv[next];
        fprintf(stderr, "[dynres] render %.1f%% -> %.1f%% of output (%ux%u -> %ux%u; gpu %.1f ms/f, scene %.1f, budget %.1f ms, %.1f fps)%c",
                a * 100.0f, b * 100.0f, (u32)(ow * a + 0.5f), (u32)(oh * a + 0.5f), (u32)(ow * b + 0.5f), (u32)(oh * b + 0.5f),
                busy, scene, budget, fps, 10);
        s_dyn.idx = next; s_dyn.down = s_dyn.up = 0; s_dyn.last_change = now; s_dyn.skip = 1;
    }
    return s_dyn.lv[s_dyn.idx];
}
static volatile LONG g_fsr_live;          /* render thread has a context: record side jitters */
static volatile u32  g_fsr_scene_off;     /* render thread's pick of the scene colour surface */
static u32 s_fsr_rec_frame = 1;           /* FIFO thread: presented frames */

/* ---- jitter: Halton(2,3), 8 phases at 1x (FSR's own sequence length) ---- */
static float fsr_halton(u32 i, u32 b) { float f = 1.0f, r = 0.0f; while (i) { f /= (float)b; r += f * (float)(i % b); i /= b; } return r; }
/* v184 diag: Home cycles 0 normal / 1 auto-exposure toggled (vs RSX_FSR_AUTOEXP) /
 * 2 no jitter / 3 FSR bypassed (no jitter, no FSR) -- live A/B for the flicker. */
static volatile int s_fsr_ab;
static int s_fsr_ab_ctx;   /* Home mode 1 state the context was made with */
/* UPSCALER_ARTIFACTS F4: the view camera's real near / far / vertical FOV,
 * published by the camera setter hook (stubs.cpp rfom_cam_capture). FSR uses
 * them for depth-based disocclusion and reprojection tolerance; the 0.1 / 1000
 * / 1.0 placeholders over- or under-reject. RSX_FSR_CAMERA=0 = placeholders. */
volatile float g_rfom_cam_near, g_rfom_cam_far, g_rfom_cam_vfov;
/* stubs.cpp: split-screen co-op is on (rfom_split_update: two local players ran
 * their look code; off once one has played alone for 60 s). */
volatile long g_rfom_split;
/* RFOM_SPLIT_AA=0 (default): no DLSS / FSR / XeSS pass (and so no frame generation)
 * while split screen is on. The temporal upscaler is built around one camera per
 * frame: jitter, motion, the camera solve and the single dispatch that replaces the
 * whole scene surface all assume it, and split screen draws two views into that
 * surface (issue #25: player 1's half black). Native rendering there instead.
 * RFOM_SPLIT_AA=1: keep them on (the 0.3.0 behaviour). */
static int fsr_split_paused(void)
{
    static int keep = -1;
    if (keep < 0) { const char* e = getenv("RFOM_SPLIT_AA"); keep = (e && atoi(e) > 0) ? 1 : 0; }
    return !keep && g_rfom_split != 0;
}
/* RFOM_SPLIT_LOD=1 (default): while split screen renders natively (above) the guest
 * samplers drop the upscaler's negative texture LOD bias (log2 of RSX_UPSCALE, -1 at
 * Performance). Kept, every texture sampled one mip too sharp with no temporal AA to
 * resolve it, and the split-screen views shimmered (issue #25). A bias set by hand
 * (RSX_LOD_BIAS / PORT_UPSCALE_LOD_BIAS = a number) is left alone. RFOM_SPLIT_LOD=0:
 * keep the upscaler's bias in split screen too (the old behaviour). */
static float fsr_split_lod_bias(float bias)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("RFOM_SPLIT_LOD");
        on = (e && *e) ? (atoi(e) > 0) : 1;
        if (on) {
            const pdq_lod_cfg c = pdq_lod_parse(getenv("PORT_UPSCALE_LOD_BIAS"));
            const char* b = getenv("RSX_LOD_BIAS");
            if (c.mode == PDQ_LOD_FIXED || (c.mode == PDQ_LOD_UNSET && b && *b && _stricmp(b, "auto"))) on = 0;
        }
    }
    return (on && bias < 0.0f && fsr_mode() && fsr_split_paused()) ? 0.0f : bias;
}
/* Title bar resolution. The guest frame is always 1280x720, and showing only that read
 * as "the game runs at 720p" on a 4K screen (issue #25); show what is really drawn. */
static void fsr_title_res(char* b, size_t n, u32 w, u32 h)
{
    const u32 ow = SC(w), oh = SC(h);
    const float u = g_up_frac;
    if (fsr_mode() && g_fsr_live && g_fsr_scene_off && u < 1.0f && !fsr_split_paused())
        snprintf(b, n, "render %ux%u -> %ux%u (game %ux%u)", (u32)((float)ow * u + 0.5f), (u32)((float)oh * u + 0.5f), ow, oh, w, h);
    else if (ow != w || oh != h) snprintf(b, n, "render %ux%u (game %ux%u)", ow, oh, w, h);
    else snprintf(b, n, "%ux%u", w, h);
}
static void fsr_camera(float* n, float* f, float* fov)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RSX_FSR_CAMERA"); on = (e && e[0] == '0') ? 0 : 1; }
    *n = 0.1f; *f = 1000.0f; *fov = 1.0f;
    const float cn = g_rfom_cam_near, cf = g_rfom_cam_far, cv = g_rfom_cam_vfov;
    if (on && cn > 0.0f && cf > cn && cv > 0.0f) { *n = cn; *f = cf; *fov = cv; }
}
/* uf: the render share the frame was recorded with (RSX_DYN_RES changes it between frames) */
static void fsr_jitter(u32 frame, float uf, float* jx, float* jy)
{
    static int jon = -1; if (jon < 0) { const char* e = getenv("RSX_FSR_JITTER"); jon = e ? atoi(e) : 1; }
    if (!jon || s_fsr_ab >= 2 || R1L('h')) { *jx = *jy = 0.0f; return; }   /* 4 too */   /* v184 diag: RSX_FSR_JITTER=0 / Home modes 2,3 */
    /* 8 phases at 1x, 8 x (output/render)^2 when upscaling (NVIDIA's guidance) */
    const float f = uf > 0.0f && uf <= 1.0f ? uf : 1.0f;
    u32 ph = (u32)(8.0f / (f * f) + 0.5f); if (ph < 8u) ph = 8u; if (ph > 72u) ph = 72u;
    const u32 i = (frame % ph) + 1u;
    *jx = fsr_halton(i, 2u) - 0.5f;
    *jy = fsr_halton(i, 3u) - 0.5f;
}

/* ---- previous-frame constant history (record side writes, GPU reads) ---- */
static ID3D12Resource* s_fsr_hist; static u8* s_fsr_hist_mapped; static int s_fsr_hist_fail;
static int fsr_hist_init(void)
{
    if (s_fsr_hist_mapped) return 1;
    if (s_fsr_hist_fail || !s_d3d.device) return 0;
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd = {0};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    { const char* e = getenv("RSX_FSR_SLOTS"); if (e && atoi(e) >= 256 && (u32)atoi(e) < s_fsr_slots) s_fsr_slots = (u32)atoi(e); }
    rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (;;) {
        rd.Width = (u64)FSR_RING * s_fsr_slots * FSR_HIST_STRIDE;
        if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&s_fsr_hist))) break;
        s_fsr_hist = NULL;
        if (s_fsr_slots <= 2048u) { s_fsr_hist_fail = 1; fprintf(stderr, "[FSR] history buffer allocation failed%c", 10); return 0; }
        s_fsr_slots = s_fsr_slots > 4096u ? 4096u : 2048u;
    }
    fprintf(stderr, "[FSR] motion history: %u draws a frame%c", s_fsr_slots, 10);
    D3D12_RANGE nr = {0, 0}; void* m = NULL;
    s_fsr_hist->lpVtbl->Map(s_fsr_hist, 0, &nr, &m);
    if (!m) { s_fsr_hist_fail = 1; return 0; }
    s_fsr_hist_mapped = (u8*)m;
    return 1;
}

typedef struct { u64 key; u32 val; u32 gen; u32 n; u8 vn; } FsrMapE;   /* n: v189 draws of this key so far (ordinal);
                                                                         vn: s_fsr_map only, the key is view-attached (fsr_key_near) */
static FsrMapE s_fsr_map[2][FSR_MAP_N];  static u32 s_fsr_map_gen[2], s_fsr_map_frame[2];
static FsrMapE s_fsr_occ[FSR_MAP_N];     static u32 s_fsr_occ_gen;
/* v189: exact-match lookups by (key, hfull) and (key, hvar), same generations as
 * s_fsr_map. The match used to walk the key's whole instance chain (up to 1024)
 * per draw: a grass field is thousands of draws of one key, so that walk was
 * quadratic -- 18% of the FIFO thread in Nottingham. */
static FsrMapE s_fsr_exf[2][FSR_MAP_N], s_fsr_exv[2][FSR_MAP_N];
/* v189: (key, ordinal) -> slot: the n-th draw of a key last frame. Swaying grass
 * never matches exactly, and searching 64 instances' signatures per clump was
 * the FIFO thread's top cost; the same-ordinal instance is tried first and kept
 * when it is close (draw order is stable while the view is). */
static FsrMapE s_fsr_ord[2][FSR_MAP_N];
static int s_fsr_map_cur; static u32 s_fsr_tab_frame, s_fsr_hist_n;
#define FSR_SIG_ROWS 16u   /* v184j: 32 -> 16 (v184e raised it; exact hashes now do the heavy lifting) */
static float s_fsr_sig[FSR_RING][FSR_HIST_SLOTS][FSR_SIG_ROWS * 4];   /* v177: per slot constant signature */
static u32   s_fsr_next[FSR_RING][FSR_HIST_SLOTS];                    /* same-key chain (0xFFFFFFFF ends) */
/* RSX_DLSS_MV_REMATCH / _LOOSE (fsr_rematch): a slot's probe point (post-viewport clip, origin probe) and the record
 * frame + 1 it is valid for (0 = not evaluated); the loose identity (program, mesh size, fetch -- no fragment
 * program, no textures) -> chain head, and its chain. */
static float s_fsr_pc[FSR_RING][FSR_HIST_SLOTS][4];
static u32   s_fsr_pcf[FSR_RING][FSR_HIST_SLOTS];
static FsrMapE s_fsr_lmap[2][FSR_MAP_N];
static u32   s_fsr_lnext[FSR_RING][FSR_HIST_SLOTS];
/* record-side object-motion counters for the "[DLSS] object motion/600" line (PORT_STATS_LOG=1) */
enum { MVR_RM_OK, MVR_RM_VL, MVR_LOOSE_OK, MVR_RM_UNCLEAR, MVR_RM_NOPROBE, MVR_RM_NOEVAL, MVR_RM_NOREF, MVR_RM_BUDGET,
       MVR_AMB_DROP, MVR_NOKEY, MVR_LOOSE_FAIL, MVR_CAM_SPLIT, MVR_CAM_FILL,
       MVR_CO_RIGID, MVR_CO_SKIN, MVR_CO_NOEVAL, MVR_CO_UNK, MVR_CO_NEAR, MVR_RM_NEARX, MVR_KEY_NEAR, MVR_KEY_PROBE, MVR_VA_STILL, MVR_VA_WORLD, MVR_N };
static volatile u32 s_mvr_st[MVR_N];
/* why a draw kept camera-only motion (dr->fsr_why): stage << 4 | re-match failure */
enum { MVW_NONE, MVW_BUDGET, MVW_UNCLEAR, MVW_NOPROBE, MVW_NOEVAL, MVW_NOREF, MVW_NOCAND, MVW_OFF, MVW_N };
enum { MVWS_NONE, MVWS_AMBIG, MVWS_LOOSE, MVWS_NOLOOSE, MVWS_OTHER, MVWS_N };
static int s_rm_why;   /* FIFO thread: the last fsr_rematch failure (MVW_*) */
/* camera-only draws whose origin is within RSX_DLSS_VIEWMODEL_W of the eye (weapon / arms), by stage and failure */
static volatile u32 s_mvn_st[MVWS_N][MVW_N], s_mvn_w[7];
/* render-side: scene draws the motion pass did not replay, by reason (fsr_mv_replay) */
enum { MVS_DRAWN, MVS_BLEND_RX, MVS_MODUL, MVS_COLOUR_OFF, MVS_DEPTH_OFF, MVS_CUTOUT, MVS_SUBVP, MVS_FPKILL, MVS_NOPSO, MVS_LATE, MVS_N };
static u32 s_mvs_st[MVS_N];
/* the solved camera (render thread, cam_solve + hold) for the FIFO thread's rematch: seqlock, odd = being written */
static volatile LONG s_rm_mseq; static double s_rm_M[16]; static volatile u32 s_rm_mframe;


static u64 fsr_mix(u64 h, u64 v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); return h * 0xFF51AFD7ED558CCDull; }
static FsrMapE* fsr_find(FsrMapE* t, u32 gen, u64 key, int insert)
{
    u32 i = (u32)(key ^ (key >> 29)) & (FSR_MAP_N - 1u);
    for (u32 n = 0; n < FSR_MAP_N; n++, i = (i + 1u) & (FSR_MAP_N - 1u)) {
        if (t[i].gen != gen) { if (!insert) return NULL; t[i].gen = gen; t[i].key = key; t[i].val = 0; t[i].n = 0; t[i].vn = 0; return &t[i]; }
        if (t[i].key == key) return &t[i];
    }
    return NULL;
}
/* v190b: start the cache miss early. The tables are 768 KB each (eight of
 * them), so every lookup missed the cache; fsr_find was ~6% of the FIFO thread
 * in a Titan fight. The keys are known well before the lookups. */
static void fsr_pf(const FsrMapE* t, u64 key)
{
    _mm_prefetch((const char*)&t[(u32)(key ^ (key >> 29)) & (FSR_MAP_N - 1u)], _MM_HINT_T0);
}

/* Called from vp_record_cb with the draw's finished constant slot. */
#define FSR_VARY_VS 1024
static u64 s_fsr_hfull[FSR_RING][FSR_HIST_SLOTS], s_fsr_hvar[FSR_RING][FSR_HIST_SLOTS];   /* v184h */
static u8 s_fsr_vary[FSR_VARY_VS][512];          /* v184g: rows seen to differ between draws of a program */
/* Last draw's constants per program, one bank per frame parity (2 x 8 MB): the
 * current bank drives the vary-learning above; the previous frame's bank keeps the
 * rows every instance shares (camera / projection) as they were last frame, for
 * the camera-motion fallback. s_fsr_bankf = record frame + 1 the bank was written. */
static float s_fsr_bank[2][FSR_VARY_VS][512 * 4];
static u32 s_fsr_bankf[2][FSR_VARY_VS];
static u8 s_fsr_multi[FSR_VARY_VS];   /* repeat draws of a program within a frame seen (saturates): its vary rows are meaningful */
static volatile u32 s_fsr_st_rec, s_fsr_st_match, s_fsr_st_over, s_fsr_st_wait, s_fsr_st_exact;   /* v184 stats */
static volatile u32 s_fsr_st_cam;                 /* draws given camera-only motion (no previous-frame match) */
static volatile u32 s_fsr_st_amb;                 /* nearest matches refused as ambiguous (RSX_DLSS_MATCH_RATIO) */
static volatile u32 s_fsr_st_vm;                  /* ...of which kept as view-attached (RSX_DLSS_VIEWMODEL_W) */
static volatile u32 s_fsr_st_common;              /* would-be ambiguous matches kept: common camera term (RSX_DLSS_MATCH_COMMON) */
static RfomNnCommon s_fsr_common[FSR_VARY_VS];    /* per program: this frame's common per-instance distance */
/* RSX_DLSS_MATCH_COMMON (default 1, 0 = off): see rfom_nn_common_hit. Without it, a fast turn made every static
 * draw of such a program "ambiguous" (the camera term dwarfs the instance differences) and dropped its correct
 * match for the camera-only split (fsr_cam_prev), which keeps that camera-following row at its current value. */
static int fsr_match_common(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RSX_DLSS_MATCH_COMMON"); v = !(e && *e == '0');
                 fprintf(stderr, "[DLSS] nearest matches sharing their program's camera term: %s (RSX_DLSS_MATCH_COMMON)%c", v ? "kept" : "ambiguity test only", 10); }
    return v;
}
static u32 s_fsr_st_zr;                           /* motion-pass draws with a CLIP_MIN/MAX depth range (render thread) */
/* RSX_DLSS_MATCH_RATIO (default 0.5, 0 = off): a nearest-by-constants match is kept only when it is at most this
 * fraction of the distance of the nearest distinct other candidate; otherwise the draw is "unmatched" and gets
 * the camera's motion (fsr_cam_prev / cam_fill) -- right for static world pieces, which are most of them. */
static float fsr_match_ratio(void)
{
    static float v = -1.0f;
    if (v < 0.0f) { const char* e = getenv("RSX_DLSS_MATCH_RATIO"); v = e && *e ? (float)atof(e) : 0.5f; if (!(v >= 0.0f) || v > 1.0f) v = 0.5f;
                    fprintf(stderr, "[DLSS] nearest-match ambiguity ratio %.2f%s (RSX_DLSS_MATCH_RATIO)%c", v, v > 0.0f ? "" : " (off)", 10); }
    return v;
}
static volatile u64 s_fsr_st_tsc;                 /* record-thread TSC ticks spent in fsr_record */
/* R1_LIVE (rsx_r1live.inc): draws recorded with no previous-frame map (never reset), and the cumulative counters --
 * render thread, every FSR dispatch and just before the 600-frame stats reset (reset = 1) */
static volatile u32 s_r1l_nohist;
static void r1l_collect(int reset)
{
    if (!s_r1l_on) return;
    static u32 last[R1C_N];
    u32 v[R1C_N]; memset(v, 0, sizeof v);
    volatile u32* m = s_mvr_st;
    v[R1C_KEY_NEAR] = m[MVR_KEY_NEAR]; v[R1C_KEY_PROBE] = m[MVR_KEY_PROBE]; v[R1C_NEARX] = m[MVR_RM_NEARX];
    v[R1C_RM_BUDGET] = m[MVR_RM_BUDGET]; v[R1C_NEAR_CAM] = m[MVR_CO_NEAR];
    v[R1C_NEAR_BUDGET] = s_mvn_st[MVWS_AMBIG][MVW_BUDGET] + s_mvn_st[MVWS_LOOSE][MVW_BUDGET];
    v[R1C_NEAR_UNCLEAR] = s_mvn_st[MVWS_AMBIG][MVW_UNCLEAR] + s_mvn_st[MVWS_LOOSE][MVW_UNCLEAR];
    v[R1C_NEAR_NOLOOSE] = s_mvn_st[MVWS_NOLOOSE][MVW_NONE] + s_mvn_st[MVWS_NOLOOSE][MVW_OFF];
    v[R1C_NEAR_OTHER] = s_mvn_st[MVWS_OTHER][MVW_NONE];
    v[R1C_RM_OK] = m[MVR_RM_OK]; v[R1C_RM_VL] = m[MVR_RM_VL]; v[R1C_LOOSE_OK] = m[MVR_LOOSE_OK]; v[R1C_LOOSE_FAIL] = m[MVR_LOOSE_FAIL];
    v[R1C_NOKEY] = m[MVR_NOKEY]; v[R1C_NOHIST] = s_r1l_nohist; v[R1C_CAM_ONLY] = m[MVR_CAM_SPLIT] + m[MVR_CAM_FILL];
    v[R1C_AMB_DROP] = m[MVR_AMB_DROP]; v[R1C_RM_UNCLEAR] = m[MVR_RM_UNCLEAR];
    v[R1C_LATE] = s_mvs_st[MVS_LATE]; v[R1C_NOPSO] = s_mvs_st[MVS_NOPSO]; v[R1C_REC] = s_fsr_st_rec;
    v[R1C_VA_STILL] = m[MVR_VA_STILL]; v[R1C_VA_WORLD] = m[MVR_VA_WORLD];
    volatile u32* c = s_r1l_blk + 16;
    for (int i = R1C_KEY_NEAR; i < R1C_N; i++) {
        c[i] += v[i] - last[i];
        last[i] = reset && i != R1C_NOHIST ? 0u : v[i];
    }
}
static volatile u32 s_fsr_disp_frame; static volatile ULONGLONG s_fsr_disp_ms;   /* v184: last FSR dispatch (render thread) */
/* RSX_DLSS_OBJMV (all three upscalers): 1 = per-object motion (previous-frame draw
 * matching) with camera motion for draws that have no match (default); 0 = camera
 * motion only for every draw (A/B); 2 = per-object, unmatched draws get zero
 * motion (the pre-fallback behaviour). Record-side only: no shader or PSO change. */
static int fsr_objmv(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RSX_DLSS_OBJMV"); v = e ? atoi(e) : 1; if (v < 0 || v > 2) v = 1;
                 if (fsr_mode()) fprintf(stderr, "[FSR] object motion: %s%c", v == 0 ? "camera only" : v == 2 ? "per object, unmatched still" : "per object + camera fallback", 10); }
    return R1L('f') ? 0 : v;
}
/* RSX_DLSS_DEBUG: what the upscaler is fed, drawn over its output (render-res
 * inputs stretched to the screen, 35% scene luminance behind):
 * mv    = |motion| x RSX_DLSS_DEBUG_SCALE (red x, green y); BLUE = exactly zero
 *         motion (static geometry must not be blue while the camera moves)
 * depth = depth fed to DLSS (magenta = no motion-pass draw covered the pixel)
 * match = per-draw previous-frame match: green exact, cyan exact instance,
 *         yellow nearest-by-constants, orange ambiguous nearest (RSX_DLSS_MATCH_RATIO),
 *         blue camera fallback, red none, magenta re-matched by position (RSX_DLSS_MV_REMATCH),
 *         white view-locked (RSX_DLSS_MV_VIEWLOCK), purple loose identity (RSX_DLSS_MV_LOOSE)
 *         (depth fed to DLSS is invalid in this mode). */
static int fsr_dbg_view(void)
{
    static int v = -1;
    if (v < 0) {
        const char* e = getenv("RSX_DLSS_DEBUG"); v = 0;
        if (e && *e) v = !_stricmp(e, "mv") ? 1 : !_stricmp(e, "depth") ? 2 : !_stricmp(e, "match") ? 3 : atoi(e);
        if (v < 0 || v > 3) v = 0;
        if (v) fprintf(stderr, "[FSR] debug view %d (RSX_DLSS_DEBUG)%c", v, 10);
    }
    return s_r1l_tint ? 3 : v;
}
static float fsr_dbg_scale(void)
{
    static float s = -1.0f;
    if (s < 0.0f) { const char* e = getenv("RSX_DLSS_DEBUG_SCALE"); s = e ? (float)atof(e) : 50.0f; if (!(s > 0.0f)) s = 50.0f; }
    return s;
}
/* Camera-only previous constants for a draw: its own rows, except those no two
 * draws of the program have ever differed in (camera, projection, lights), which
 * come from the previous frame's bank. Written to a spare history slot of this
 * frame; returns its byte offset, or ~0 when the program can't be split.
 * s_fsr_cp_still: set when ~0 means "the shared rows did not change" (FIFO thread). */
static int s_fsr_cp_still;
static u64 fsr_cam_prev(int vs_idx, const char* csrc, const float* epi, const u32* rows, u32 nr, u32 fr, u32 ring)
{
    /* 16+ repeat draws seen: enough to have learned which rows are per instance */
    if (vs_idx < 0 || vs_idx >= FSR_VARY_VS || s_fsr_multi[vs_idx] < 16u || !nr) return ~0ull;
    if (s_fsr_bankf[(fr - 1u) & 1u][vs_idx] != fr) return ~0ull;   /* program not drawn last frame */
    if (s_fsr_hist_n >= s_fsr_slots) return ~0ull;
    const u8* vy = s_fsr_vary[vs_idx];
    const float* pb = s_fsr_bank[(fr - 1u) & 1u][vs_idx];
    int any = 0;
    for (u32 i = 0; i < nr; i++) if (!vy[rows[i]] && memcmp(pb + rows[i] * 4, csrc + (size_t)rows[i] * 16, 16)) { any = 1; break; }
    if (!any) { s_fsr_cp_still = 1; return ~0ull; }   /* shared rows unchanged: camera still, zero motion is exact */
    const u32 slot = s_fsr_hist_n++;
    const u64 off = ((u64)ring * s_fsr_slots + slot) * FSR_HIST_STRIDE;
    u8* hp = s_fsr_hist_mapped + off;
    s_fsr_hfull[ring][slot] = 0; s_fsr_hvar[ring][slot] = 0;
    if (vs_idx < s_d3d.vp_vs_n && s_d3d.vp_vs[vs_idx].c_all) memcpy(hp, csrc, 512u * 16u);
    /* write-only into the upload heap; per-row source picked here */
    for (u32 i = 0; i < nr; i++) {
        const u32 r = rows[i];
        memcpy(hp + (size_t)r * 16, vy[r] ? (const void*)(csrc + (size_t)r * 16) : (const void*)(pb + r * 4), 16);
    }
    memcpy(hp + 8192, epi, 48);
    return off;
}
/* ---- RFOM_DLSS_CAM: exact camera motion from the game's own matrices ----
 * The motion pass only covers pixels some replayed draw wrote: the sky / clear
 * colour, depth-test-off draws, draws whose motion VS is still compiling and
 * draws past the slot limit kept motion 0 and depth 1 ("did not move, far"), and
 * draws with no previous-frame match (mt 0) wrote motion 0 -- smearing against
 * the background whenever the camera turned. With RFOM_DLSS_CAM=exact (default)
 * those pixels get the CAMERA's motion, reprojected through the scene depth by
 * M = this frame's clip -> last frame's clip, solved on the CPU from the game's
 * real vertex constants (rsx_vp_cpu.h runs the vertex program):
 *   candidates  draws matched as "exact instance" (mt 2: the per-instance rows
 *               identical to a draw of last frame, so the object is static and
 *               only the shared rows -- camera / projection -- changed); last
 *               frame's shared rows come from the previous bank, as in
 *               fsr_cam_prev. Each gives M = Ep*Ap * inverse(Ec*Ac).
 *   agreement   the M most other candidates agree with to 2e-3 NDC (at least 2
 *               and half of them, from up to RFOM_DLSS_CAM_N draws, at most 2 per
 *               program). No agreement / no candidates: the old behaviour
 *               (motion 0) for those pixels -- the fallback.
 *   cut         RFOM_DLSS_CUT=1 (default): an exact M that throws most of the
 *               screen off the previous frame resets the upscaler's history
 *               (and frame generation's).
 * RFOM_DLSS_CAM=fallback (or 0): none of this; the motion pass as before. */
static int dlss_cam_exact(void)
{
    static int v = -1;
    if (v < 0) {
        const char* e = getenv("RFOM_DLSS_CAM"); v = 1;
        if (e && *e && (!_stricmp(e, "fallback") || !_stricmp(e, "0") || !_stricmp(e, "off") || !_stricmp(e, "vote"))) v = 0;
        if (fsr_mode()) fprintf(stderr, "[DLSS] camera motion: %s (RFOM_DLSS_CAM)%c",
                                v ? "exact (game matrices fill uncovered / unmatched pixels; per-draw motion unchanged)" : "fallback (per-draw motion only)", 10);
    }
    return v;
}
static int dlss_env_i(const char* name, int def, int lo, int hi)
{
    const char* e = getenv(name); int v = e && *e ? atoi(e) : def;
    return v < lo ? lo : v > hi ? hi : v;
}
static int dlss_cam_n(void) { static int v = -1; if (v < 0) v = dlss_env_i("RFOM_DLSS_CAM_N", 8, 2, 16); return v; }
/* RFOM_DLSS_CAM_MIDZ (default 1, 0 = old): camera candidates compared at mid scene depths too (rsx_vp_cpu.h vpcpu_mdist) */
static void dlss_cam_midz_init(void) { static int d; if (!d) { d = 1; vpcpu_mdist_midz = dlss_env_i("RFOM_DLSS_CAM_MIDZ", 1, 0, 1); } }
/* RFOM_DLSS_CAM_PLURALITY (default 0): when the vote fails, use a unique largest
 * agreeing group of 2+ (see cam_solve). RFOM_DLSS_CAM_TOL: agreement in ndc (2e-3). */
static int dlss_cam_plur(void) { static int v = -1; if (v < 0) v = dlss_env_i("RFOM_DLSS_CAM_PLURALITY", 0, 0, 1); return v; }
/* RFOM_DLSS_CAM_MEDOID (default 1; 0 = off): when the vote fails, the medoid candidate if the candidates agree
 * far better than "no camera motion" would (vpcpu_medoid); the fill and DLSS-G get it instead of zero motion. */
static int dlss_cam_med(void) { static int v = -1; if (v < 0) v = dlss_env_i("RFOM_DLSS_CAM_MEDOID", 1, 0, 1); return v; }
static double dlss_cam_tol(void)
{
    static double v = -1.0;
    if (v < 0.0) { const char* e = getenv("RFOM_DLSS_CAM_TOL"); v = e && *e ? atof(e) : 2e-3; if (!(v > 0.0) || v > 0.1) v = 2e-3; }
    return v;
}
/* RFOM_DLSS_CAM_TOL2 (default 0.01 ndc, 0 = off): when the strict vote fails, a second vote at this looser
 * tolerance (a majority of 3+ candidates). R1 r1_1424: 50-91% of combat frames fell back to the 3-frame hold /
 * no camera motion while 5-8 of 8 candidates agreed within 0.004-0.01 ndc; a few px of camera error is far
 * nearer than no camera motion for DLSS-G during a pan. */
static double dlss_cam_tol2(void)
{
    static double v = -1.0;
    if (v < 0.0) { const char* e = getenv("RFOM_DLSS_CAM_TOL2"); v = e && *e ? atof(e) : 0.01; if (!(v >= 0.0) || v > 0.05) v = 0.01; }
    return v;
}
/* RFOM_DLSS_CAM_MEDOID_REL (default 0.75, 0 = the old 1/3 with a 0.02 ndc cap): the medoid is taken when its
 * median spread is at most this fraction of its motion (cap 0.05 ndc). R1 r1_1500: unsolved combat frames had
 * 6 of 8 candidates within 15-25% of each other's motion (spread 0.3-0.7x of 0.02-0.09 ndc motion, growing with
 * shake); identity is off by the whole motion and the 3-frame hold by the shake's frame-to-frame change. */
static double dlss_cam_med_rel(void)
{
    static double v = -1.0;
    if (v < 0.0) { const char* e = getenv("RFOM_DLSS_CAM_MEDOID_REL"); v = e && *e ? atof(e) : 0.75;
                   if (!(v >= 0.0) || v > 1.0) v = 0.75; }
    return v;
}
static int dlss_cut_on(void) { static int v = -1; if (v < 0) v = dlss_env_i("RFOM_DLSS_CUT", 1, 0, 1); return v; }
static int dlss_mv_zoff(void) { static int v = -1; if (v < 0) v = dlss_env_i("RFOM_DLSS_MV_ZOFF", 1, 0, 1); return v; }
#define CAM_MAX 16
typedef struct {
    volatile u32 tag;            /* record frame these entries belong to (0 = being reset) */
    volatile u32 n;              /* candidates written (M[0..n) complete) */
    u32 elig, tried, bad;        /* mt 2 draws seen / evaluated / refused by the evaluator */
    u32 mt[5];                   /* scene draws by match type this frame */
    float jnx, jny;              /* this frame's clip-space jitter */
    u32 prog[CAM_MAX];
    u8 probe[CAM_MAX];           /* RFOM_DLSS_CAM_REP: a left-out program's probe (scored, not voted with) */
    u32 rskip;                   /* candidates left out by RFOM_DLSS_CAM_REP this frame */
    double M[CAM_MAX][16];
} CamFrame;
static CamFrame s_cam[FSR_RING];
/* RFOM_DLSS_CAM_REP (default 1, 0 = off): programs whose camera candidates keep landing far from the solved camera
 * (rfom_camrep_step) stop taking candidate slots. Scored on the render thread (cam_solve), read on the FIFO thread
 * (cam_note); a stale read only delays one decision by a frame. */
static int dlss_cam_rep(void)
{
    static int v = -1;
    if (v < 0) { v = dlss_env_i("RFOM_DLSS_CAM_REP", 1, 0, 1);
                 fprintf(stderr, "[DLSS] camera candidates: %s%c", v ? "programs that keep disagreeing with the solved camera are left out (RFOM_DLSS_CAM_REP=0: off)"
                                                                     : "every program (RFOM_DLSS_CAM_REP=0)", 10); }
    return v;
}
typedef struct { volatile u32 hash; rfom_camrep_t r; } CamRep;
static CamRep s_cam_rep[512];
static CamRep* cam_rep(u32 hash) { return &s_cam_rep[(hash * 2654435761u) >> 23]; }
typedef struct { u32 hash; u8 st; signed char pa; u8 pk; u8 rel; u8 vz; } CamProg;   /* st: 0 unknown, 1 position attribute pa, 2 can't evaluate;
                                                                         pk (fsr_rematch probe): 0 unknown, 1 runs, 2 refused;
                                                                         rel / vz: 0 unknown, 1 yes, 2 no (fsr_prog_rel / fsr_vm_proj) */
static CamProg s_cam_prog[512];
/* RSX_DLSS_CAM_NOSKIN (default 1, 0 = off): programs that read their transform through the address register
 * (c[A0 + 31..37]: a skinned mesh's bone palette -- characters, ragdolls, the arms) are not camera candidates. Their
 * "camera" is the bone's motion: two programs of one character agree with each other and outvoted the world
 * (York: FD7203A5 / 946AC541 tied the static world 494DC340 / 03B2CA99 / 3D5A3940, so most turning frames had no
 * camera, and RFOM_DLSS_CAM_REP then left the world programs out). */
static int dlss_cam_noskin(void) { static int v = -1; if (v < 0) v = dlss_env_i("RSX_DLSS_CAM_NOSKIN", 1, 0, 1); return v; }
static int fsr_prog_rel(const VPVSEntry* ve, CamProg* pg)
{
    if (!pg->rel) pg->rel = vpcpu_uses_rel(ve->ucode, ve->ucode_n) ? 1 : 2;
    return pg->rel == 1;
}
/* RSX_DLSS_VIEWMODEL_NEAR (default 1, 0 = the eye-distance rule only): the first-person weapon is told by the camera
 * it was drawn with (rfom_vm_by_near: the weapon camera's near plane, decoded from the draw's c[10] / c[11]) instead
 * of by how close its object origin is to the eye. Programs that don't take clip z / w from c[10] / c[11] keep the
 * distance rule. */
static int fsr_vm_near_on(void) { static int v = -1; if (v < 0) v = dlss_env_i("RSX_DLSS_VIEWMODEL_NEAR", 1, 0, 1); return v; }
/* 1 weapon camera, 0 world camera, -1 undecided (off, or not a c[8..11] projection) */
static int fsr_vm_proj(const VPVSEntry* ve, CamProg* pg, const char* csrc)
{
    if (!fsr_vm_near_on() || !ve->ucode || !ve->ucode_n) return -1;
    if (!pg->vz) pg->vz = vpcpu_reads_const(ve->ucode, ve->ucode_n, 10) && vpcpu_reads_const(ve->ucode, ve->ucode_n, 11) ? 1 : 2;
    if (pg->vz != 1) return -1;
    const float* c = (const float*)csrc;
    double n;
    if (!rfom_proj_near(c + 10 * 4, c + 11 * 4, &n)) return -1;
    return rfom_vm_by_near(n, (double)g_rfom_cam_near);
}
static CamFrame* cam_frame(u32 fr)
{
    CamFrame* cf = &s_cam[fr % FSR_RING];
    if (cf->tag != fr) {
        cf->tag = 0; MemoryBarrier();
        cf->n = 0; cf->elig = cf->tried = cf->bad = cf->rskip = 0; memset(cf->mt, 0, sizeof cf->mt);
        MemoryBarrier(); cf->tag = fr;
    }
    return cf;
}
/* FIFO thread, a scene draw just matched: maybe a camera candidate. */
static void cam_note(const D3D12DrawRecord* dr, int vs_idx, const char* csrc, const float* epi,
                     const u32* rows, u32 nr, u32 fr, CamFrame* cf)
{
    if (dr->fsr_mt < 5) cf->mt[dr->fsr_mt]++;
    if (dr->fsr_mt != 2) return;
    cf->elig++;
    if (cf->n >= (u32)dlss_cam_n() || !nr) return;
    if (vs_idx < 0 || vs_idx >= s_d3d.vp_vs_n || vs_idx >= FSR_VARY_VS) return;
    const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
    if (!ve->ucode || !ve->ucode_n) return;
    CamProg* pg = &s_cam_prog[(ve->hash * 2654435761u) >> 23];
    if (pg->hash != ve->hash) { pg->hash = ve->hash; pg->st = 0; pg->pa = -1; pg->pk = 0; pg->rel = 0; pg->vz = 0; }
    if (dlss_cam_noskin() && fsr_prog_rel(ve, pg)) return;
    if (s_fsr_multi[vs_idx] < 16u || s_fsr_bankf[(fr - 1u) & 1u][vs_idx] != fr) return;
    int per = 0;
    for (u32 i = 0; i < cf->n; i++) if (cf->prog[i] == ve->hash) per++;
    if (per >= 2) return;
    int probe = 0;
    if (dlss_cam_rep()) {
        const CamRep* rp = cam_rep(ve->hash);
        if (rp->hash == ve->hash && rp->r.out) {
            if (!rfom_camrep_probe(ve->hash, fr)) { cf->rskip++; return; }
            probe = 1;
        }
    }
    if (pg->st == 2) return;
    cf->tried++;
    static float cur[512 * 4], prv[512 * 4];   /* FIFO thread only */
    memcpy(cur, csrc, sizeof cur);
    memcpy(prv, csrc, sizeof prv);
    const u8* vy = s_fsr_vary[vs_idx];
    const float* pb = s_fsr_bank[(fr - 1u) & 1u][vs_idx];
    int any = 0;
    for (u32 i = 0; i < nr; i++) {
        const u32 r = rows[i];
        if (vy[r] || !memcmp(prv + r * 4, pb + r * 4, 16)) continue;
        memcpy(prv + r * 4, pb + r * 4, 16); any = 1;
    }
    double M[16];
    if (!any) {
        memset(M, 0, sizeof M); M[0] = M[5] = M[10] = M[15] = 1.0;
    } else {
        if (pg->st == 0) {
            const int pa = vpcpu_find_pos(ve->ucode, ve->ucode_n, cur, ve->inmask);
            if (pa < 0) { pg->st = 2; cf->bad++; return; }
            pg->pa = (signed char)pa; pg->st = 1;
        }
        double Ac[16], Ap[16];
        if (!vpcpu_affine(ve->ucode, ve->ucode_n, cur, pg->pa, Ac) || !vpcpu_affine(ve->ucode, ve->ucode_n, prv, pg->pa, Ap) ||
            !vpcpu_camera(Ac, epi, Ap, epi, M)) { cf->bad++; return; }
    }
    const u32 k = cf->n;
    memcpy(cf->M[k], M, sizeof M); cf->prog[k] = ve->hash; cf->probe[k] = (u8)probe;
    MemoryBarrier();
    cf->n = k + 1u;
}

/* RSX_DLSS_VIEWMODEL_W (default 1.0 world units, 0 = off): an ambiguous nearest match whose object origin lies this
 * close to the eye is the first-person weapon. Its pieces (drum halves, sights: same mesh, instance rows that turn
 * with the view) went ambiguous in fast turns and were given the static world's camera motion -- the carbine
 * ghosted in generated frames while the background swept the other way. Such a draw keeps its nearest match. */
static float fsr_vm_w(void)
{
    static float v = -1.0f;
    if (v < 0.0f) { const char* e = getenv("RSX_DLSS_VIEWMODEL_W"); v = e && *e ? (float)atof(e) : 1.0f; if (!(v >= 0.0f) || v > 100.0f) v = 1.0f;
                    fprintf(stderr, "[DLSS] view-attached ambiguous draws keep their match within %.2f units of the eye%s (RSX_DLSS_VIEWMODEL_W)%c", v, v > 0.0f ? "" : " (off)", 10); }
    return v;
}
/* FIFO thread: is this draw's object origin within fsr_vm_w() of the eye? At most 256 evaluations a frame. */
static int fsr_vm_near(int vs_idx, const char* csrc, u32 fr)
{
    const float thr = fsr_vm_w();
    if (!(thr > 0.0f) || vs_idx < 0 || vs_idx >= s_d3d.vp_vs_n) return 0;
    const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
    if (!ve->ucode || !ve->ucode_n) return 0;
    CamProg* pg = &s_cam_prog[(ve->hash * 2654435761u) >> 23];
    if (pg->hash != ve->hash) { pg->hash = ve->hash; pg->st = 0; pg->pa = -1; pg->pk = 0; pg->rel = 0; pg->vz = 0; }
    const int pv = fsr_vm_proj(ve, pg, csrc);
    if (pv >= 0) return pv;
    static u32 bf, bn;
    if (bf != fr) { bf = fr; bn = 0; }
    if (bn >= 256u) return 0;
    if (pg->st == 2) return 0;   /* skinned / not evaluable: no single object origin */
    bn++;
    static float c[512 * 4];   /* FIFO thread only */
    memcpy(c, csrc, sizeof c);
    if (pg->st == 0) {
        const int pa = vpcpu_find_pos(ve->ucode, ve->ucode_n, c, ve->inmask);
        if (pa < 0) { pg->st = 2; return 0; }
        pg->pa = (signed char)pa; pg->st = 1;
    }
    float v[16][4], o[4];
    vpcpu_attr_default(v);   /* position (0,0,0,1): the object's origin */
    if (!vpcpu_run(ve->ucode, ve->ucode_n, c, (const float (*)[4])v, o)) return 0;
    return rfom_viewmodel_near(o[0], o[1], o[3], thr);
}

/* ---- per-object motion for draws that would get camera-only motion ----
 * RSX_DLSS_MV_REMATCH (default 1, 0 = off: the old drop): a nearest-by-constants match refused as ambiguous
 * (RSX_DLSS_MATCH_RATIO) is resolved by WHERE the object is instead of dropped for camera-only motion: a probe point
 * of the object (its origin; skinned meshes: their root bone, every non-position input 0.25) is run through the
 * vertex program (rsx_vp_cpu.h) with this draw's constants and with each of the 4 nearest candidates' previous-
 * frame constants (the history slot), and the candidate whose point lies where the object would have been last frame
 * if it had stayed put -- this draw's own per-instance rows with last frame's camera rows, or through the solved
 * camera -- is taken when it is clearly nearer than the runner-up (RSX_DLSS_MV_REMATCH_RATIO, default 0.5) and within
 * 0.5 ndc. A moving door, a walking character, a turning vehicle stays near that spot (its own motion); a
 * neighbouring copy of it does not. Match type 6 (magenta in RSX_DLSS_DEBUG=match).
 * RSX_DLSS_MV_VIEWLOCK (default 1): for a draw whose probe point lies within RSX_DLSS_VIEWMODEL_W of the eye (the
 * first-person weapon and arms, skinned ones included -- fsr_vm_near can't evaluate those), "stayed put on SCREEN"
 * also counts: such a draw follows the view, its camera-only motion is the background's sweep (ghosting). Never
 * zero motion made up: the pick is always a real previous-frame draw, whose constants give the motion. Static world
 * geometry is never within the eye distance. Match type 7 (white).
 * RSX_DLSS_MV_LOOSE (default 1): a draw whose key (program, fragment program, mesh size, textures) had no draw last
 * frame -- its fragment program or a texture changed (animated material, display, muzzle glow on the weapon) --
 * looks for last frame's draws of the same program and mesh size under any material, verified the same way with a
 * tighter limit (0.05 ndc). Match type 8 (purple).
 * RSX_DLSS_MV_REMATCH_N (default 256) / RSX_DLSS_MV_REMATCH_US (default 2000): at most this many draws / microseconds a frame
 * are spent re-matching (FIFO thread cost); the rest keep the old camera-only motion ("over budget") -- except draws
 * whose key is view-attached (fsr_key_near: origin within RSX_DLSS_VIEWMODEL_W of the eye -- weapon / arms, drawn among
 * the world): still re-matched, at most 128 a frame.
 * RSX_DLSS_MV_DIAG=1 (diagnostic, default 0): every scene draw's origin is probed (clip x, y, w) and, while frame
 * generation is on, every 3rd frame's draws within 4 units of the eye are logged ([FG-MVN] lines, at most 300 frames). */
static int fsr_mv_rematch_on(void)
{
    static int v = -1;
    if (v < 0) { v = dlss_env_i("RSX_DLSS_MV_REMATCH", 1, 0, 1);
                 fprintf(stderr, "[DLSS] ambiguous object matches: %s%c", v ? "re-matched by screen position (RSX_DLSS_MV_REMATCH=0: dropped)"
                                                                           : "dropped for camera motion (RSX_DLSS_MV_REMATCH=0)", 10); }
    return v && !R1L('d');
}
static int fsr_mv_viewlock_on(void)
{
    static int v = -1;
    if (v < 0) { v = dlss_env_i("RSX_DLSS_MV_VIEWLOCK", 1, 0, 1);
                 fprintf(stderr, "[DLSS] view-locked draws (weapon / arms): %s%c", v ? "matched to the draw that stayed on screen (RSX_DLSS_MV_VIEWLOCK=0: off)"
                                                                                    : "off (RSX_DLSS_MV_VIEWLOCK=0)", 10); }
    return v && !R1L('c');
}
static int fsr_mv_loose_on(void)
{
    static int v = -1;
    if (v < 0) { v = dlss_env_i("RSX_DLSS_MV_LOOSE", 1, 0, 1);
                 fprintf(stderr, "[DLSS] draws whose material changed: %s%c", v ? "matched by program and mesh, verified by position (RSX_DLSS_MV_LOOSE=0: off)"
                                                                               : "camera motion (RSX_DLSS_MV_LOOSE=0)", 10); }
    return v && !R1L('d');
}
static int fsr_mv_diag(void) { static int v = -1; if (v < 0) { v = dlss_env_i("RSX_DLSS_MV_DIAG", 0, 0, 1); if (v) fprintf(stderr, "[DLSS] RSX_DLSS_MV_DIAG=1: every draw's origin probed, [FG-MVN] lines while frame generation is on%c", 10); } return v; }
static int fsr_mv_rm_n(void) { static int v = -1; if (v < 0) v = dlss_env_i("RSX_DLSS_MV_REMATCH_N", 256, 0, 8192); return R1L('e') ? 8192 : v; }
static double fsr_mv_rm_ratio(void)
{
    static double v = -1.0;
    if (v < 0.0) { const char* e = getenv("RSX_DLSS_MV_REMATCH_RATIO"); v = e && *e ? atof(e) : 0.5; if (!(v > 0.0) || v > 1.0) v = 0.5; }
    return v;
}
static CamProg* fsr_cam_prog(const VPVSEntry* ve)
{
    CamProg* pg = &s_cam_prog[(ve->hash * 2654435761u) >> 23];
    if (pg->hash != ve->hash) { pg->hash = ve->hash; pg->st = 0; pg->pa = -1; pg->pk = 0; pg->rel = 0; pg->vz = 0; }
    return pg;
}
/* view-attached (weapon / arms): by the camera the draw used (fsr_vm_proj), else origin probe o within thr of the eye */
static int fsr_vm_is(int vs_idx, const char* csrc, const float o[4], float thr)
{
    if (!(thr > 0.0f)) return 0;
    if (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n) {
        const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
        const int pv = fsr_vm_proj(ve, fsr_cam_prog(ve), csrc);
        if (pv >= 0) return pv;
    }
    return (o[0] != 0.0f || o[1] != 0.0f || o[2] != 0.0f || o[3] != 0.0f) && rfom_viewmodel_near(o[0], o[1], o[3], thr);
}
/* FIFO thread: the program's position input, once (st 1 rigid / 2 skinned, morphing or not evaluable) */
static void fsr_prog_st(const VPVSEntry* ve, CamProg* pg, const char* csrc)
{
    if (pg->st) return;
    static float c[512 * 4];
    memcpy(c, csrc, sizeof c);
    const int pa = vpcpu_find_pos(ve->ucode, ve->ucode_n, c, ve->inmask);
    if (pa < 0) pg->st = 2; else { pg->pa = (signed char)pa; pg->st = 1; }
}
static const float s_rm_pts[5][3] = { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 1, 0, 0 }, { 0, 1, 0 } };
/* Probe point k of the object under constants c, through the viewport epilogue epi (posscale, posoffset).
 * o = pre-epilogue clip (for rfom_viewmodel_near), q = post-epilogue clip. 0 = the program can't be run. */
static int fsr_probe(const VPVSEntry* ve, const CamProg* pg, const float* c, const float* epi, int k, float o[4], float q[4])
{
    float v[16][4];
    for (int i = 0; i < 16; i++) { v[i][0] = v[i][1] = v[i][2] = v[i][3] = 0.25f; }
    const int pa = pg->st == 1 && pg->pa >= 0 ? pg->pa : 0;
    v[pa][0] = s_rm_pts[k][0]; v[pa][1] = s_rm_pts[k][1]; v[pa][2] = s_rm_pts[k][2]; v[pa][3] = 1.0f;
    if (!vpcpu_run(ve->ucode, ve->ucode_n, c, (const float (*)[4])v, o)) return 0;
    q[0] = o[0] * epi[0] + o[3] * epi[4]; q[1] = o[1] * epi[1] + o[3] * epi[5];
    q[2] = o[2] * epi[2] + o[3] * epi[6]; q[3] = o[3];
    return 1;
}
/* 16-byte rows out of the history slot: upload heap (write-combined), so streaming loads */
static void fsr_wc_rows(float* dst, const u8* hp, const u32* rows, u32 nr)
{
    for (u32 i = 0; i < nr; i++) {
        const u32 r = rows[i];
#ifdef __SSE4_1__
        _mm_storeu_si128((__m128i*)(void*)(dst + r * 4), _mm_stream_load_si128((__m128i*)(void*)(hp + (size_t)r * 16)));
#else
        memcpy(dst + r * 4, hp + (size_t)r * 16, 16);
#endif
    }
}
/* last solved camera, if recent (render thread publishes it; the record thread runs up to FSR_LEAD frames ahead) */
static int fsr_rm_camera(u32 fr, double M[16])
{
    for (int t = 0; t < 2; t++) {
        const LONG s1 = s_rm_mseq;
        if (s1 & 1) { YieldProcessor(); continue; }
        MemoryBarrier();
        memcpy(M, s_rm_M, 16 * sizeof(double));
        const u32 mf = s_rm_mframe;
        MemoryBarrier();
        if (s_rm_mseq != s1) continue;
        return mf && fr - mf <= FSR_LEAD + 2u;
    }
    return 0;
}
/* Re-match: pick one of cand[0..nc) (previous-frame slots of ring pr) as this draw's previous-frame draw, or -1.
 * *vl = the pick won on the view-locked (stayed on screen) term. */
/* RSX_DLSS_MV_REMATCH_US (default 2000, 0 = no limit): FIFO-thread time a frame may spend re-matching, in TSC ticks */
static u64 fsr_rm_tsc_cap(void)
{
    static int us = -1; static u64 t0, cap; static LARGE_INTEGER q0, qf;
    if (us < 0) { us = dlss_env_i("RSX_DLSS_MV_REMATCH_US", 2000, 0, 100000); QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0); t0 = __rdtsc(); }
    if (!us || R1L('e')) return 0;
    if (!cap) {   /* TSC rate from the first >= 50 ms after start-up (3 GHz until then) */
        LARGE_INTEGER q1; QueryPerformanceCounter(&q1);
        const double s = qf.QuadPart ? (double)(q1.QuadPart - q0.QuadPart) / (double)qf.QuadPart : 0.0;
        if (s < 0.05) return (u64)us * 3000u;
        cap = (u64)((double)(__rdtsc() - t0) / s * 1e-6 * us); if (!cap) cap = 1;
    }
    return cap;
}
static int fsr_rematch_body(int vs_idx, const char* csrc, const float* epi, const u32* rows, u32 nr, u32 fr, u32 ring, u32 slot,
                            const u32* cand, int nc, double lim, int* vl, int nocap);
static int fsr_rm_fail(int mvr, int why) { s_mvr_st[mvr]++; s_rm_why = why; return -1; }
/* the draw's object origin (one vertex-program run) lies within RSX_DLSS_VIEWMODEL_W of the eye: weapon / arms */
static int fsr_rm_near_quick(int vs_idx, const char* csrc, const float* epi)
{
    const float vm = fsr_vm_w();
    if (!fsr_mv_viewlock_on() || !(vm > 0.0f) || vs_idx < 0 || vs_idx >= s_d3d.vp_vs_n) return 0;
    const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
    if (!ve->ucode || !ve->ucode_n) return 0;
    CamProg* pg = fsr_cam_prog(ve);
    const int pv = fsr_vm_proj(ve, pg, csrc);
    if (pv >= 0) return pv;
    if (pg->pk == 2) return 0;
    fsr_prog_st(ve, pg, csrc);
    float o[4], q[4];
    if (!fsr_probe(ve, pg, (const float*)csrc, epi, 0, o, q)) return 0;
    return (o[0] != 0.0f || o[1] != 0.0f || o[2] != 0.0f || o[3] != 0.0f) && rfom_viewmodel_near(o[0], o[1], o[3], vm);
}
static int fsr_mblur(void);
static int fsr_vmk_env(void)
{
    static int v = -1; if (v < 0) v = dlss_env_i("PORT_MBLUR_WEAPON_MASK", 1, 0, 1);   /* 0 = no weapon mask (old blur) */
    return v;
}
/* PORT_MBLUR weapon mask: is this view-attached-key draw near the eye in THIS draw? The key's fsr_key_near answer is
 * carried per mesh/material for up to 64 frames, so a world mesh that once passed near the eye would stay unblurred for
 * about a second; the mask re-probes each such draw every frame (one vertex-program run, view-attached keys only, at
 * most 512 a frame, then the cached answer). Only while motion blur is on: the motion-vector path never reads it. */
static int fsr_vm_fresh(int vs_idx, const char* csrc, const float* epi, u32 fr)
{
    static u32 bf, bn;   /* FIFO thread only */
    if (bf != fr) { bf = fr; bn = 0; }
    if (bn >= 512u) return 1;
    bn++;
    return fsr_rm_near_quick(vs_idx, csrc, epi);
}
/* Is this draw key view-attached (weapon / arms)? Probed on the key's first draw of a frame when last frame had no
 * answer for it (and every 64th frame per key), carried in the key's map entry: 2 near the eye, 1 not, 0 unknown
 * (over the 256 probes a frame). Matched weapon draws are never re-matched, so the over-budget path could not learn
 * it from them; FMD2 showed every near-eye over-budget fallback dropped before the 64-probe cap reached the weapon. */
static u8 fsr_key_near(int vs_idx, const char* csrc, const float* epi, u32 fr)
{
    static u32 bf, bn;   /* FIFO thread only */
    if (bf != fr) { bf = fr; bn = 0; }
    if (bn >= 256u) return 0;
    bn++; s_mvr_st[MVR_KEY_PROBE]++;
    if (!fsr_rm_near_quick(vs_idx, csrc, epi)) return 1;
    s_mvr_st[MVR_KEY_NEAR]++;
    return 2;
}
/* RSX_DLSS_MV_VIEWSTILL (default 1, 0 = off): a draw left with camera-only motion (ambiguous and not re-matched, or
 * a new key without a loose match -- the weapon switching vertex programs) whose origin is near the eye and sits where
 * last frame's view-attached pieces were (not where the camera alone would have moved it: rfom_va_still) follows the
 * view: it gets zero screen motion (match type 7, white) instead of the camera's, which smeared the gun across fast
 * turns (FMD2: blue gun body, why 0x11 / 0x30). Same rule as engines that output camera-relative velocity for the
 * first-person viewmodel; independent of the re-match budget (a probe or two per weapon key a frame). */
static int fsr_mv_viewstill_on(void)
{
    static int v = -1;
    if (v < 0) { v = dlss_env_i("RSX_DLSS_MV_VIEWSTILL", 1, 0, 1);
                 fprintf(stderr, "[DLSS] view-attached draws without a match (weapon / arms): %s%c", v ? "zero screen motion when they followed the view (RSX_DLSS_MV_VIEWSTILL=0: camera motion)"
                                                                                                      : "camera motion (RSX_DLSS_MV_VIEWSTILL=0)", 10); }
    return v && !R1L('b') && !R1L('i');
}
#define FSR_VA_N 32u
static RfomMvPt s_fsr_va[2][FSR_VA_N]; static u32 s_fsr_va_n[2], s_fsr_va_f[2];   /* FIFO thread: view-attached points by frame parity */
/* the draw's origin probe: o = pre-epilogue clip (rfom_viewmodel_near), q = post-epilogue clip; 0 = no usable point */
static int fsr_va_probe(int vs_idx, const char* csrc, const float* epi, float o[4], float q[4])
{
    if (vs_idx < 0 || vs_idx >= s_d3d.vp_vs_n) return 0;
    const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
    if (!ve->ucode || !ve->ucode_n) return 0;
    CamProg* pg = fsr_cam_prog(ve);
    if (pg->pk == 2) return 0;
    fsr_prog_st(ve, pg, csrc);
    if (!fsr_probe(ve, pg, (const float*)csrc, epi, 0, o, q)) return 0;
    return o[0] != 0.0f || o[1] != 0.0f || o[2] != 0.0f || o[3] != 0.0f;
}
static void fsr_va_add(u32 fr, RfomMvPt p)
{
    const u32 b = fr & 1u;
    if (s_fsr_va_f[b] != fr) { s_fsr_va_f[b] = fr; s_fsr_va_n[b] = 0; }
    if (!p.ok || s_fsr_va_n[b] >= FSR_VA_N) return;
    for (u32 i = 0; i < s_fsr_va_n[b]; i++) { const double d = rfom_mv_pt_dist(s_fsr_va[b][i], p); if (d >= 0.0 && d < 0.005) return; }
    s_fsr_va[b][s_fsr_va_n[b]++] = p;
}
/* a view-attached key's first draw this frame: its origin is next frame's reference */
static void fsr_va_note(int vs_idx, const char* csrc, const float* epi, u32 fr)
{
    float o[4], q[4];
    if (fsr_va_probe(vs_idx, csrc, epi, o, q) && fsr_vm_is(vs_idx, csrc, o, fsr_vm_w())) fsr_va_add(fr, rfom_mv_pt(q));
}
/* kn: 2 view-attached key, 0 unknown (1 = known far: never asked). At most 128 probes a frame (64 for unknown keys). */
static int fsr_va_still(int vs_idx, const char* csrc, const float* epi, u32 fr, int kn)
{
    static u32 nf, nk, nu;   /* FIFO thread only */
    if (nf != fr) { nf = fr; nk = nu = 0; }
    if (kn == 2 ? nk >= 128u : nu >= 64u) return 0;
    if (kn == 2) nk++; else nu++;
    float o[4], q[4];
    if (!fsr_va_probe(vs_idx, csrc, epi, o, q) || !fsr_vm_is(vs_idx, csrc, o, fsr_vm_w())) return 0;
    const RfomMvPt p = rfom_mv_pt(q);
    if (!p.ok) return 0;
    const u32 b = (fr - 1u) & 1u;
    double obs = -1.0;
    if (s_fsr_va_f[b] == fr - 1u)
        for (u32 i = 0; i < s_fsr_va_n[b]; i++) { const double d = rfom_mv_pt_dist(s_fsr_va[b][i], p); if (d >= 0.0 && (obs < 0.0 || d < obs)) obs = d; }
    double cam = -1.0;
    { double M[16], out[2];
      if (fsr_rm_camera(fr, M) && vpcpu_reproj(M, p.x, p.y, (double)q[2] / q[3], out)) {
          RfomMvPt c; c.x = out[0]; c.y = out[1]; c.w = 0.0; c.ok = 1; cam = rfom_mv_pt_dist(p, c); } }
    if (!rfom_va_still(obs, cam)) { if (obs >= 0.0) s_mvr_st[MVR_VA_WORLD]++; return 0; }
    fsr_va_add(fr, p);
    return 1;
}
/* kn: the key's fsr_key_near state. A view-attached key (2) is re-matched past the time and draw caps (at most 128 such
 * draws a frame); an unknown key (0) over the time cap gets the old one-probe check (64 a frame); a known far key fails. */
static int fsr_rematch(int vs_idx, const char* csrc, const float* epi, const u32* rows, u32 nr, u32 fr, u32 ring, u32 slot,
                       const u32* cand, int nc, double lim, int* vl, int kn)
{
    static u32 tf, nk; static u64 used;   /* FIFO thread only */
    *vl = 0;
    if (tf != fr) { tf = fr; used = 0; nk = 0; }
    const u64 cap = fsr_rm_tsc_cap();
    s_rm_why = MVW_NONE;
    const int nocap = kn == 2 && nk < 128u;
    if (nocap) nk++;
    if (cap && used >= cap) {   /* over budget: the weapon and arms (drawn among the world) still get re-matched */
        if (!nocap) {
            static u32 nf, nn;
            if (nf != fr) { nf = fr; nn = 0; }
            if (kn != 0 || nn >= 64u) return fsr_rm_fail(MVR_RM_BUDGET, MVW_BUDGET);
            nn++;
            if (!fsr_rm_near_quick(vs_idx, csrc, epi)) return fsr_rm_fail(MVR_RM_BUDGET, MVW_BUDGET);
        }
        s_mvr_st[MVR_RM_NEARX]++;
    }
    const u64 t0 = __rdtsc();
    const int r = fsr_rematch_body(vs_idx, csrc, epi, rows, nr, fr, ring, slot, cand, nc, lim, vl, nocap);
    used += __rdtsc() - t0;
    return r;
}
static int fsr_rematch_body(int vs_idx, const char* csrc, const float* epi, const u32* rows, u32 nr, u32 fr, u32 ring, u32 slot,
                            const u32* cand, int nc, double lim, int* vl, int nocap)
{
    *vl = 0;
    if (nc <= 0 || vs_idx < 0 || vs_idx >= s_d3d.vp_vs_n || !nr) { s_rm_why = MVW_NOCAND; return -1; }
    const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
    if (!ve->ucode || !ve->ucode_n) return fsr_rm_fail(MVR_RM_NOEVAL, MVW_NOEVAL);
    static u32 bf, bn;   /* FIFO thread only */
    if (bf != fr) { bf = fr; bn = 0; }
    if (!nocap) {
        if (bn >= (u32)fsr_mv_rm_n()) return fsr_rm_fail(MVR_RM_BUDGET, MVW_BUDGET);
        bn++;
    }
    CamProg* pg = fsr_cam_prog(ve);
    if (pg->pk == 2) return fsr_rm_fail(MVR_RM_NOEVAL, MVW_NOEVAL);
    fsr_prog_st(ve, pg, csrc);
    const float* cc = (const float*)csrc;
    /* the probe point: the origin, else the first unit point in front of the eye */
    float o[4], q[4], o0[4] = { 0, 0, 0, 0 }; int k = -1;
    for (int t = 0; t < 5 && k < 0; t++) {
        if (!fsr_probe(ve, pg, cc, epi, t, o, q)) { pg->pk = 2; return fsr_rm_fail(MVR_RM_NOEVAL, MVW_NOEVAL); }
        pg->pk = 1;
        if (rfom_mv_pt(q).ok) k = t;
        if (t == 0) {   /* cache: next frame's draws of this object find it without re-running it */
            memcpy(o0, o, sizeof o0);
            memcpy(s_fsr_pc[ring][slot], q, sizeof q); s_fsr_pcf[ring][slot] = fr + 1u;
        }
    }
    if (k < 0) return fsr_rm_fail(MVR_RM_NOPROBE, MVW_NOPROBE);
    const RfomMvPt pc = rfom_mv_pt(q);
    const float vm = fsr_vm_w();
    const int near_eye = fsr_mv_viewlock_on() && fsr_vm_is(vs_idx, csrc, o0, vm);
    static float buf[512 * 4];   /* FIFO thread only */
    /* where the object was last frame if it stayed put: (a) own per-instance rows + last frame's shared rows */
    RfomMvPt rs[2]; int nrs = 0;
    if (vs_idx < FSR_VARY_VS && s_fsr_multi[vs_idx] >= 16u && s_fsr_bankf[(fr - 1u) & 1u][vs_idx] == fr) {
        const u8* vy = s_fsr_vary[vs_idx]; const float* pb = s_fsr_bank[(fr - 1u) & 1u][vs_idx];
        memcpy(buf, csrc, sizeof buf);
        for (u32 i = 0; i < nr; i++) if (!vy[rows[i]]) memcpy(buf + rows[i] * 4, pb + rows[i] * 4, 16);
        float o1[4], q1[4];
        if (fsr_probe(ve, pg, buf, epi, k, o1, q1)) { rs[nrs] = rfom_mv_pt(q1); if (rs[nrs].ok) nrs++; }
    }
    /* (b) through the last solved camera */
    { double M[16], out[2];
      if (fsr_rm_camera(fr, M) && vpcpu_reproj(M, pc.x, pc.y, (double)q[2] / q[3], out)) {
          rs[nrs].x = out[0]; rs[nrs].y = out[1]; rs[nrs].w = 0.0; rs[nrs].ok = 1; nrs++; } }
    if (!nrs && !near_eye) return fsr_rm_fail(MVR_RM_NOREF, MVW_NOREF);
    double sc[8]; int vlw[8];
    if (nc > 8) nc = 8;
    const u32 pr = (fr - 1u) % FSR_RING;
    for (int i = 0; i < nc; i++) {
        const u32 c = cand[i];
        float qc[4];
        sc[i] = -1.0; vlw[i] = 0;
        if (k == 0 && s_fsr_pcf[pr][c] == fr) memcpy(qc, s_fsr_pc[pr][c], sizeof qc);
        else {
            const u8* hp = s_fsr_hist_mapped + ((u64)pr * s_fsr_slots + c) * FSR_HIST_STRIDE;
            float ep[12], oc[4];
            memcpy(buf, csrc, sizeof buf);
            fsr_wc_rows(buf, hp, rows, nr);
            { static const u32 er[3] = { 0, 1, 2 }; fsr_wc_rows(ep, hp + 8192, er, 3); }
            if (!fsr_probe(ve, pg, buf, ep, k, oc, qc)) continue;
            if (k == 0) { memcpy(s_fsr_pc[pr][c], qc, sizeof qc); s_fsr_pcf[pr][c] = fr; }
        }
        const RfomMvPt p = rfom_mv_pt(qc);
        for (int r = 0; r < nrs; r++) { const double d = rfom_mv_pt_dist(p, rs[r]); if (d >= 0.0 && (sc[i] < 0.0 || d < sc[i])) sc[i] = d; }
        if (near_eye) { const double d = rfom_mv_pt_dist(p, pc); if (d >= 0.0 && (sc[i] < 0.0 || d < sc[i])) { sc[i] = d; vlw[i] = 1; } }
    }
    const int b = rfom_mv_rematch_pick(sc, nc, fsr_mv_rm_ratio(), lim);
    if (b < 0) return fsr_rm_fail(MVR_RM_UNCLEAR, MVW_UNCLEAR);
    *vl = vlw[b];
    return b;
}
/* up to K slots of a previous-frame chain nearest this draw's signature (nearest first) */
static int fsr_chain_topk(u32 head, const u32* next, const float (*sigs)[FSR_SIG_ROWS * 4], const float* sig, u32* out, int K)
{
    float d[8]; int n = 0, walked = 0;
    for (u32 c = head; c != 0xFFFFFFFFu && walked < 64; c = next[c], walked++) {
        const float* ps = sigs[c]; float s = 0.0f;
        for (u32 j = 0; j < FSR_SIG_ROWS * 4; j++) { const float df = ps[j] - sig[j]; s += df < 0.0f ? -df : df; }
        if (!(s == s)) continue;
        int p = n < K ? n : K;
        while (p > 0 && d[p - 1] > s) { if (p < K) { d[p] = d[p - 1]; out[p] = out[p - 1]; } p--; }
        if (p < K) { d[p] = s; out[p] = c; if (n < K) n++; }
    }
    return n;
}

/* RSX_FSR_FASTMATCH (default 0): the same per-draw motion matching, cheaper on the FIFO thread.
 *   - a draw whose matched constant rows all equal its program's previous draw this frame (a mesh split by
 *     material: same world matrix) takes that draw's identity hashes instead of hashing every row again;
 *   - the nearest-by-constants search walks the instance chain first and prefetches the candidates'
 *     signatures, then runs the unchanged distance loop over them.
 * Same inputs, same arithmetic, same order: the matches and motion vectors are identical.
 * =2: check + measure. 64-frame blocks alternate the old and the new path; new-path blocks also run the old
 * code on the same inputs and count any difference; every 600 frames one "[FSR] fastmatch" line with the
 * mismatch counts and the record cost per scene draw of each path, by phase (verification time excluded). */
static int s_fsr_fm = -1;
static int fsr_fastmatch(void)
{
    if (s_fsr_fm < 0) {
        s_fsr_fm = dlss_env_i("RSX_FSR_FASTMATCH", 0, 0, 2);
        if (s_fsr_fm) fprintf(stderr, "[FSR] fast motion matching on%s (RSX_FSR_FASTMATCH)%c",
                              s_fsr_fm == 2 ? " -- check mode: old/new A/B every 64 frames, verified" : "", 10);
    }
    return s_fsr_fm;
}
typedef struct { u32 tag, nr, vh; int nv; u64 hf, hv; } FsrHMemo;   /* tag = record frame + 1 */
static FsrHMemo s_fsr_hmemo[FSR_VARY_VS];
enum { FMP_KEY, FMP_ROWS, FMP_HASH, FMP_LOOKUP, FMP_CHAIN, FMP_AMBIG, FMP_FALLBACK, FMP_DIAG, FMP_TAIL, FMP_N };
static u64 s_fm_ph[2][FMP_N], s_fm_tot[2], s_fm_draws[2], s_fm_frames[2];
static u64 s_fm_vcyc, s_fm_t, s_fm_hash_n, s_fm_memo_n, s_fm_hash_bad, s_fm_chain_n, s_fm_chain_bad;
static int s_fm_cur = -1;   /* this draw: -1 not timed, 0 old path, 1 new path (FIFO thread only) */
#define FM_PH(k) do { if (s_fm_cur >= 0) { const u64 _t = __rdtsc(); s_fm_ph[s_fm_cur][k] += _t - s_fm_t; s_fm_t = _t; } } while (0)
/* the nearest-by-constants loop exactly as in fsr_record_impl (the check mode's reference) */
static void fsr_chain_ref(u32 head, const u32* next, const float (*sigs)[FSR_SIG_ROWS * 4], const float* sig,
                          float ratio, int n, u32* best, float* bd, float* bd2)
{
    for (u32 c = head; c != 0xFFFFFFFFu && n < 64; c = next[c], n++) {
        const float* ps = sigs[c]; float dsum = 0.0f;
        const float lim = ratio > 0.0f ? *bd2 : *bd;
        for (u32 k = 0; k < FSR_SIG_ROWS * 4; k += 4) {
            for (u32 j = 0; j < 4; j++) { const float df = ps[k + j] - sig[k + j]; dsum += df < 0.0f ? -df : df; }
            if (dsum >= lim) break;
        }
        if (!(dsum == dsum)) continue;
        if (rfom_nn_feed(dsum, bd, bd2)) { *best = c; if (dsum == 0.0f) break; }
    }
}
/* RSX_FSR_FASTMATCH: the same, with the chain walked and the signatures prefetched first */
static void fsr_chain_fast(u32 head, const u32* next, const float (*sigs)[FSR_SIG_ROWS * 4], const float* sig,
                           float ratio, int n, u32* best, float* bd, float* bd2)
{
    if (n >= 64) return;
    u32 cl[64]; int cn = 0;
    for (u32 c = head; c != 0xFFFFFFFFu && n + cn < 64; c = next[c]) {
        cl[cn++] = c;
        const char* p = (const char*)sigs[c];
        _mm_prefetch(p, _MM_HINT_T0); _mm_prefetch(p + 64, _MM_HINT_T0);
        _mm_prefetch(p + 128, _MM_HINT_T0); _mm_prefetch(p + 192, _MM_HINT_T0);
        _mm_prefetch(p + sizeof sigs[0] - 1, _MM_HINT_T0);
    }
    for (int i = 0; i < cn; i++) {
        const u32 c = cl[i];
        const float* ps = sigs[c]; float dsum = 0.0f;
        const float lim = ratio > 0.0f ? *bd2 : *bd;
        for (u32 k = 0; k < FSR_SIG_ROWS * 4; k += 4) {
            for (u32 j = 0; j < 4; j++) { const float df = ps[k + j] - sig[k + j]; dsum += df < 0.0f ? -df : df; }
            if (dsum >= lim) break;
        }
        if (!(dsum == dsum)) continue;
        if (rfom_nn_feed(dsum, bd, bd2)) { *best = c; if (dsum == 0.0f) break; }
    }
}
/* FIFO thread, at each record frame's end (RSX_FSR_FASTMATCH=2 only) */
static void fsr_fm_frame_end(u32 fr)
{
    if (s_fsr_fm != 2) return;
    s_fm_frames[(fr >> 6) & 1u]++;
    if ((fr + 1u) % 600u) return;
    static LARGE_INTEGER q0; static u64 c0;
    LARGE_INTEGER q1, qf; const u64 c1 = __rdtsc();
    QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf);
    const double tpus = (q0.QuadPart && c1 > c0 && q1.QuadPart > q0.QuadPart)
                      ? (double)(c1 - c0) / ((double)(q1.QuadPart - q0.QuadPart) * 1e6 / (double)qf.QuadPart) : 0.0;
    q0 = q1; c0 = c1;
    if (tpus > 0.0) {
        double us[2][FMP_N + 1], ms[2];
        for (int m = 0; m < 2; m++) {
            const double d = s_fm_draws[m] ? (double)s_fm_draws[m] : 1.0;
            for (int k = 0; k < FMP_N; k++) us[m][k] = (double)s_fm_ph[m][k] / tpus / d;
            us[m][FMP_N] = (double)s_fm_tot[m] / tpus / d;
            ms[m] = s_fm_frames[m] ? (double)s_fm_tot[m] / tpus / 1000.0 / (double)s_fm_frames[m] : 0.0;
        }
        fprintf(stderr, "[FSR] fastmatch check: verified %llu hash memo hits of %llu hashed draws (%llu mismatches), %llu chain searches"
                        " (%llu mismatches) | old: %llu draws, %.3f us/draw, %.3f ms/frame | new: %llu draws, %.3f us/draw, %.3f ms/frame%c",
                (unsigned long long)s_fm_memo_n, (unsigned long long)s_fm_hash_n, (unsigned long long)s_fm_hash_bad,
                (unsigned long long)s_fm_chain_n, (unsigned long long)s_fm_chain_bad,
                (unsigned long long)s_fm_draws[0], us[0][FMP_N], ms[0], (unsigned long long)s_fm_draws[1], us[1][FMP_N], ms[1], 10);
        for (int m = 0; m < 2; m++)
            fprintf(stderr, "[FSR] fastmatch %s us/draw: key+history %.3f, rows %.3f, vary+hash %.3f, lookups %.3f, chain %.3f,"
                            " ambiguity/rematch %.3f, fallback %.3f, diag %.3f, tail %.3f%c", m ? "new" : "old",
                    us[m][FMP_KEY], us[m][FMP_ROWS], us[m][FMP_HASH], us[m][FMP_LOOKUP], us[m][FMP_CHAIN],
                    us[m][FMP_AMBIG], us[m][FMP_FALLBACK], us[m][FMP_DIAG], us[m][FMP_TAIL], 10);
    }
    memset(s_fm_ph, 0, sizeof s_fm_ph); memset(s_fm_tot, 0, sizeof s_fm_tot);
    memset(s_fm_draws, 0, sizeof s_fm_draws); memset(s_fm_frames, 0, sizeof s_fm_frames);
    s_fm_hash_n = s_fm_memo_n = s_fm_hash_bad = s_fm_chain_n = s_fm_chain_bad = 0;
}

static void fsr_record_impl(D3D12DrawRecord* dr, int vs_idx, char* dst, const char* csrc, const float* epi);
/* R1_MM_RENDER_THREAD=1 (test, default 0; needs RSX_ASYNC): the motion
 * matching of scene draws (fsr_record_impl, ~1.4 ms a frame on the FIFO
 * walker) runs on the render thread instead, just before it replays the
 * batch. The walker only snapshots what the matcher reads -- the draw's
 * constant rows (the program's static runs, or the whole bank), its 48-byte
 * epilogue, the record frame, the upscale share and the draw's vertex count
 * as they are at record time -- into a per-draw-buffer list; the render
 * thread runs the same matcher over it in record order (and the frame-end
 * statistics at the same points). The matcher's own state is then only ever
 * touched by the render thread. Not bit-identical: inputs the render thread
 * publishes (camera data, the history-lead wait) are fresher there. A list
 * that overflows its 32 MB arena gives the rest of the batch the jitter-only
 * path the matcher uses when its history is full (counted in the log). */
typedef struct {
    D3D12DrawRecord* dr; char* dst; u32 coff; int vs_idx; u32 fr, cnt; float uf; u8 kind, full; u16 lo, rows; float epi[12];   /* kind 0 = run snapshot, 1 = frame end, 2 = delta rows lo..lo+rows */
} FsrMmd;
#define MMD_ARENA (32u << 20)
#define MMD_MAX   (MAX_DRAWS * 2u)
static FsrMmd* s_mmd_e[2]; static u8* s_mmd_a[2]; static u32 s_mmd_n[2], s_mmd_used[2];
static u32 s_mmd_over, s_mmd_fail;
static const FsrMmd* s_mmd_cur;   /* matcher: the deferred draw being matched (NULL = live call) */
/* R1_MM_THREAD (default 1; 0 = off, implies R1_MM_RENDER_THREAD): the deferred list is matched
 * by its own thread while the walker is still recording the batch, so the
 * render thread only waits for the tail before it replays. The walker
 * publishes each filled entry (s_mmd_pub) and seals the list when it hands
 * the batch off (s_mmd_sealed); the matcher walks batches in hand-off order
 * (they alternate between the two draw buffers) and counts the batches it
 * finished (s_mmd_fin); the render thread waits for fin == sealed and resets
 * the list. Same entries, same order, same matcher as R1_MM_RENDER_THREAD;
 * only the thread that runs it differs. */
static int s_mm_thread;
static volatile LONG s_mmd_pub[2];
static volatile LONG s_mmd_sealed;   /* batches the walker has handed off */
static int rsx_async(void);
static DWORD WINAPI mmd_thread(LPVOID p);
static int mm_rt_on(void)
{
    static int en = -1;
    if (en < 0) {
        const char* e = getenv("R1_MM_RENDER_THREAD");
        const char* t = getenv("R1_MM_THREAD");
        s_mm_thread = (t && *t) ? (atoi(t) > 0) : 1;   /* default on; R1_MM_THREAD=0 = off */
        en = (((e && atoi(e) > 0) || s_mm_thread) && rsx_async()) ? 1 : 0;
        if (!en) s_mm_thread = 0;
        if (en) {
            for (int b = 0; b < 2; b++) {
                s_mmd_e[b] = (FsrMmd*)malloc(sizeof(FsrMmd) * MMD_MAX);
                s_mmd_a[b] = (u8*)_aligned_malloc(MMD_ARENA, 64);
                if (!s_mmd_e[b] || !s_mmd_a[b]) en = 0;
            }
            if (!en) s_mm_thread = 0;
            if (s_mm_thread && !CreateThread(NULL, 1u << 20, mmd_thread, (LPVOID)(intptr_t)(T_DRAWS == s_draws_buf[1]), 0, NULL)) s_mm_thread = 0;
            fprintf(stderr, "[FSR] R1_MM_RENDER_THREAD: motion matching on %s%s%c",
                    s_mm_thread ? "its own thread (R1_MM_THREAD)" : "the render thread", en ? "" : " FAILED (out of memory)", 10);
        }
    }
    return en;
}
static FsrMmd* mmd_new(u32 bytes)
{
    const int b = T_DRAWS == s_draws_buf[1];
    if (s_mmd_n[b] >= MMD_MAX || s_mmd_used[b] + bytes > MMD_ARENA) return NULL;
    FsrMmd* e = &s_mmd_e[b][s_mmd_n[b]++];
    e->coff = s_mmd_used[b]; s_mmd_used[b] += (bytes + 15u) & ~15u;
    return e;
}
/* FIFO walker: queue a scene draw's matching for the render thread. */
#pragma comment(lib, "synchronization.lib")
/* R1_MM_THREAD: entries 0..n of list b are filled; hand them to the matcher thread. */
static void mmd_publish(int b)
{
    _ReadWriteBarrier();
    const LONG n = (LONG)s_mmd_n[b];
    s_mmd_pub[b] = n;
    if (!(n & 15)) WakeByAddressSingle((PVOID)&s_mmd_pub[b]);
}
/* FIFO walker, at hand-off of the batch in draws[]: its list is complete. */
static void fsr_mmd_seal(const D3D12DrawRecord* draws)
{
    if (!s_mm_thread) return;
    const int b = draws == s_draws_buf[1];
    mmd_publish(b);
    InterlockedIncrement(&s_mmd_sealed);
    WakeByAddressSingle((PVOID)&s_mmd_pub[b]);
}
static int s_mmd_delta = -1;   /* R1_MM_DELTA (default 1): snapshot only the constant rows written since the last snapshot */
static int s_mmd_bank_ok;      /* walker: a full snapshot has been queued */
static int s_mmd_delta_chk = -1;
static __declspec(align(16)) char s_mmd_bank[512u * 16u];   /* the matcher's copy of the bank (one matching thread at a time) */
static void mmd_push(D3D12DrawRecord* dr, int vs_idx, char* dst, const char* csrc, const float* epi)
{
    dr->fsr = 0; dr->fsr_up = 0.0f;
    if (!dr->rt_off || dr->rt_off != g_fsr_scene_off) return;
    const int b = T_DRAWS == s_draws_buf[1];
    if (s_mmd_delta < 0) { const char* d = getenv("R1_MM_DELTA"); s_mmd_delta = (d && *d) ? (atoi(d) > 0) : 1; }
    /* csrc is the walker's rsx_state bank; its write range (rsx_commands.c) is only used here */
    rsx_state* const st = (rsx_state*)(csrc - offsetof(rsx_state, vertex_constants));
    const VPVSEntry* ve = NULL;
    u32 lo = 0, rows = 0, bytes;
    int full = 0;
    if (s_mmd_delta) {
        if (!s_mmd_bank_ok) rows = 512u;
        else if (st->vertex_constants_dirty) { lo = st->vertex_constants_lo; rows = st->vertex_constants_hi - lo + 1u; }
        bytes = rows * 16u;
    } else {
        ve = (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n) ? &s_d3d.vp_vs[vs_idx] : NULL;
        full = !ve || ve->c_all || !ve->crun_n;
        bytes = 512u * 16u;
        if (!full) { bytes = 0; for (u32 r = 0; r < ve->crun_n; r++) bytes += (u32)ve->crun[r][1] * 16u; }
    }
    FsrMmd* e = mmd_new(bytes);
    if (!e) {   /* arena full: jitter only, as the matcher does with its history full (a delta stays pending) */
        s_mmd_over++;
        if (!s_fsr_hist_mapped) return;
        const u32 fr = s_fsr_rec_frame; const float uf = g_up_frac;
        dr->fsr_up = uf; dr->fsr_frame = fr;
        float jx, jy; fsr_jitter(fr, uf, &jx, &jy);
        const float nx = 2.0f * jx / ((float)SC(s_d3d.width) * uf), ny = -2.0f * jy / ((float)SC(s_d3d.height) * uf);
        float* vpx = (float*)(dst + 8192);
        vpx[4] = epi[4] + nx; vpx[5] = epi[5] + ny;
        return;
    }
    e->kind = s_mmd_delta ? 2 : 0; e->full = (u8)full; e->dr = dr; e->dst = dst; e->vs_idx = vs_idx;
    e->lo = (u16)lo; e->rows = (u16)rows;
    e->fr = s_fsr_rec_frame; e->uf = g_up_frac; e->cnt = dr->ib_count ? dr->ib_count : dr->vertex_count;
    memcpy(e->epi, epi, sizeof e->epi);
    u8* a = s_mmd_a[b] + e->coff;
    if (s_mmd_delta) {
        if (rows) memcpy(a, csrc + (size_t)lo * 16u, (size_t)rows * 16u);
        st->vertex_constants_dirty = 0; s_mmd_bank_ok = 1;
        if (s_mmd_delta_chk < 0) { const char* d = getenv("R1_MM_DELTA"); s_mmd_delta_chk = (d && atoi(d) == 2); }
        if (s_mmd_delta_chk) {   /* R1_MM_DELTA=2: the deltas rebuild the bank exactly (walker-side shadow) */
            static __declspec(align(16)) char sh[512u * 16u]; static u32 nchk, nbad;
            if (rows) memcpy(sh + (size_t)lo * 16u, csrc + (size_t)lo * 16u, (size_t)rows * 16u);
            nchk++; if (memcmp(sh, csrc, sizeof sh)) { nbad++; memcpy(sh, csrc, sizeof sh); }
            if (!(nchk & 0x3FFFFu)) fprintf(stderr, "[FSR] R1_MM_DELTA check: %u draws, %u with a stale bank%c", nchk, nbad, 10);
        }
    } else if (full) memcpy(a, csrc, 512u * 16u);
    else for (u32 r = 0; r < ve->crun_n; r++) {
        const size_t n = (size_t)ve->crun[r][1] * 16u;
        memcpy(a, csrc + (size_t)ve->crun[r][0] * 16u, n); a += n;
    }
    if (s_mm_thread) mmd_publish(b);
}
static void fsr_record_timed(D3D12DrawRecord* dr, int vs_idx, char* dst, const char* csrc, const float* epi);
static volatile LONG s_mmd_fin;   /* R1_MM_THREAD: batches the matcher thread has finished */
/* Match deferred entry i of list b (render thread or matcher thread). */
static int mmd_run_one(int b, u32 i)
{
    char* const cs = s_mmd_bank;
    const FsrMmd* e = &s_mmd_e[b][i];
    if (e->kind == 1) { fsr_fm_frame_end(e->fr); return 0; }
    const u8* a = s_mmd_a[b] + e->coff;
    if (e->kind == 2) { if (e->rows) memcpy(cs + (size_t)e->lo * 16u, a, (size_t)e->rows * 16u); }
    else if (e->full) memcpy(cs, a, 512u * 16u);
    else {
        const VPVSEntry* ve = &s_d3d.vp_vs[e->vs_idx];
        for (u32 r = 0; r < ve->crun_n; r++) {
            const size_t k = (size_t)ve->crun[r][1] * 16u;
            memcpy(cs + (size_t)ve->crun[r][0] * 16u, a, k); a += k;
        }
    }
    s_mmd_cur = e;
    fsr_record_timed(e->dr, e->vs_idx, e->dst, cs, e->epi);
    s_mmd_cur = NULL;
    return 1;
}
static DWORD WINAPI mmd_thread(LPVOID p)
{
    LONG k = 0; int m = (int)(intptr_t)p; LONG d = 0; u32 idle = 0;
    for (;;) {
        const LONG s = s_mmd_sealed;
        _ReadWriteBarrier();
        const LONG pb = s_mmd_pub[m];
        _ReadWriteBarrier();
        if (pb > d) {
            const u64 t0 = __rdtsc();
            for (LONG i = d; i < pb; i++) mmd_run_one(m, (u32)i);
            d = pb; idle = 0;
            if (s_wm_on > 0) s_wm_mt_busy += __rdtsc() - t0;
            continue;
        }
        if (s > k) {   /* sealed: pub[m] is final */
            _mm_sfence();   /* jitter rows (write-combined upload memory) out before the render thread replays */
            d = 0; k++; m ^= 1;
            InterlockedExchange(&s_mmd_fin, k);
            WakeByAddressAll((PVOID)&s_mmd_fin);
            continue;
        }
        if (++idle < 32) { _mm_pause(); continue; }   /* sleep, don't spin: on laptops spinning costs the game threads boost clock */
        LONG want = pb;
        WaitOnAddress(&s_mmd_pub[m], &want, sizeof want, 1);
    }
    return 0;
}
/* Render thread, before it replays the batch in draws[] (R1_MM_RENDER_THREAD). */
static void fsr_mmd_run(const D3D12DrawRecord* draws)
{
    if (!s_mmd_e[0]) return;
    const int b = draws == s_draws_buf[1];
    if (s_mm_thread) {   /* R1_MM_THREAD: the walker sealed this batch at hand-off; wait for the matcher's tail */
        const u64 t0 = s_wm_on > 0 ? __rdtsc() : 0;
        const LONG want = s_mmd_sealed;
        u32 spin = 0;
        for (;;) {
            LONG f = s_mmd_fin;
            if (f >= want) break;
            if (++spin < 2000) { _mm_pause(); continue; }
            WaitOnAddress(&s_mmd_fin, &f, sizeof f, 1);
        }
        if (t0) { s_wm_rt_mm += __rdtsc() - t0; s_wm_rt_mm_n += s_mmd_n[b]; }
        s_mmd_n[b] = 0; s_mmd_used[b] = 0; s_mmd_pub[b] = 0;
    } else {
        const u32 n = s_mmd_n[b];
        if (!n) return;
        const u64 t0 = s_wm_on > 0 ? __rdtsc() : 0;
        u32 nd = 0;
        for (u32 i = 0; i < n; i++) nd += (u32)mmd_run_one(b, i);
        s_mmd_n[b] = 0; s_mmd_used[b] = 0;
        _mm_sfence();   /* the jitter rows written into the batch's constant slots */
        if (t0) { s_wm_rt_mm += __rdtsc() - t0; s_wm_rt_mm_n += nd; }
    }
    if (s_mmd_over) {
        static u32 logged = 0;
        if (s_mmd_over != logged && s_mmd_fail++ < 20) {
            logged = s_mmd_over;
            fprintf(stderr, "[FSR] R1_MM_RENDER_THREAD: %u scene draws jittered without motion (deferred list full)%c", s_mmd_over, 10);
        }
    }
}
static void fsr_record(D3D12DrawRecord* dr, int vs_idx, char* dst, const char* csrc, const float* epi)
{
    if (!dr) return;
    if (!g_fsr_live) { dr->fsr = 0; dr->fsr_up = 0.0f; return; }
    const int wm = wm_push(WM_MM);
    if (mm_rt_on()) mmd_push(dr, vs_idx, dst, csrc, epi);
    else fsr_record_timed(dr, vs_idx, dst, csrc, epi);
    wm_pop(wm);
}
static void fsr_record_timed(D3D12DrawRecord* dr, int vs_idx, char* dst, const char* csrc, const float* epi)
{
    const u64 t0 = __rdtsc(), v0 = s_fm_vcyc;
    s_fm_cur = -1;
    fsr_record_impl(dr, vs_idx, dst, csrc, epi);
    const u64 dt = __rdtsc() - t0 - (s_fm_vcyc - v0);   /* RSX_FSR_FASTMATCH=2: the verification is not record time */
    s_fsr_st_tsc += dt;
    if (s_fm_cur >= 0) { s_fm_tot[s_fm_cur] += dt; s_fm_draws[s_fm_cur]++; s_fm_cur = -1; }
}
static void fsr_record_impl(D3D12DrawRecord* dr, int vs_idx, char* dst, const char* csrc, const float* epi)
{
    if (!dr) return;
    dr->fsr = 0; dr->fsr_up = 0.0f;
    /* R1_MM_RENDER_THREAD: a deferred draw passed this check (and took these inputs) when it was recorded */
    const FsrMmd* const md = s_mmd_cur;
    if (!md && (!g_fsr_live || !dr->rt_off || dr->rt_off != g_fsr_scene_off)) return;
    if (!fsr_hist_init()) return;
    s_fsr_st_rec++;
    const u32 fr = md ? md->fr : s_fsr_rec_frame;
    const float uf = md ? md->uf : g_up_frac;   /* one value per draw: jitter scale and viewport agree */
    const u32 dcnt = md ? md->cnt : (dr->ib_count ? dr->ib_count : dr->vertex_count);
    dr->fsr_up = uf; dr->fsr_frame = fr;
    if (fr != s_fsr_tab_frame) {
        /* v184: don't overwrite history the GPU may still read. The previous
         * frame's batch is already with the render thread here, so this only
         * waits for work that is in flight (30 ms cap; off when FSR is idle). */
        if (!md && s_fsr_disp_frame && GetTickCount64() - s_fsr_disp_ms < 250) {
            const ULONGLONG t0 = GetTickCount64();
            while (fr - s_fsr_disp_frame > FSR_LEAD && GetTickCount64() - t0 < 30) { s_fsr_st_wait++; SwitchToThread(); }
        }
        s_fsr_tab_frame = fr; s_fsr_hist_n = 0;
        s_fsr_map_cur ^= 1; s_fsr_map_gen[s_fsr_map_cur]++; s_fsr_map_frame[s_fsr_map_cur] = fr;
        s_fsr_occ_gen++;
    }
    if (s_fsr_hist_n >= s_fsr_slots) {
        /* v184: out of history slots (York: 4700 scene draws > 3072). Still
         * jitter it -- an un-jittered draw among jittered ones z-fights its
         * own light passes and shakes against the rest. No motion for it. */
        s_fsr_st_over++;
        float jx, jy; fsr_jitter(fr, uf, &jx, &jy);
        const float nx = 2.0f * jx / ((float)SC(s_d3d.width) * uf), ny = -2.0f * jy / ((float)SC(s_d3d.height) * uf);
        float* vpx = (float*)(dst + 8192);
        vpx[4] = epi[4] + nx; vpx[5] = epi[5] + ny;
        return;
    }
    const int fm = fsr_fastmatch() == 1 || (s_fsr_fm == 2 && ((fr >> 6) & 1u));   /* RSX_FSR_FASTMATCH */
    const int fmv = s_fsr_fm == 2 && fm;                                            /* ...=2: verify it */
    if (s_fsr_fm == 2) { s_fm_cur = fm; s_fm_t = __rdtsc(); }
    /* which draw is this: program, mesh size, material, nth such draw this frame */
    u64 h = 0x84222325CBF29CE4ull;
    h = fsr_mix(h, (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n) ? s_d3d.vp_vs[vs_idx].hash : 0xFFFFFFFFu);
    h = fsr_mix(h, dr->fp_addr);
    h = fsr_mix(h, dcnt);
    h = fsr_mix(h, dr->tex[0].raw);
    h = fsr_mix(h, ((u64)dr->gf << 32) | dr->tex[1].raw);
    fsr_pf(s_fsr_map[s_fsr_map_cur], h); fsr_pf(s_fsr_map[s_fsr_map_cur ^ 1], h);
    /* RSX_DLSS_MV_LOOSE: the same program and mesh size under any fragment program / textures */
    const int loose = fsr_objmv() == 1 && fsr_mv_loose_on();
    u64 hl = 0;
    if (loose) {
        hl = fsr_mix(fsr_mix(fsr_mix(0x51ED270B27C4F3A9ull, (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n) ? s_d3d.vp_vs[vs_idx].hash : 0xFFFFFFFFu),
                             dcnt), dr->gf) ^ 3u;
        fsr_pf(s_fsr_lmap[s_fsr_map_cur], hl); fsr_pf(s_fsr_lmap[s_fsr_map_cur ^ 1], hl);
    }

    const u32 slot = s_fsr_hist_n++;
    const u32 ring = fr % FSR_RING;
    s_fsr_pcf[ring][slot] = 0;
    const u64 cur_off = ((u64)ring * s_fsr_slots + slot) * FSR_HIST_STRIDE;
    u8* hp = s_fsr_hist_mapped + cur_off;
    if (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n && !s_d3d.vp_vs[vs_idx].c_all) {
        const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
        for (u32 r = 0; r < ve->crun_n; r++)
            memcpy(hp + (size_t)ve->crun[r][0] * 16, csrc + (size_t)ve->crun[r][0] * 16, (size_t)ve->crun[r][1] * 16);
    } else memcpy(hp, csrc, 512u * 16u);
    /* v165e: the constants come from the CPU-side bank, never read back from
     * dst -- that is an upload heap (write-combined), and reading it back cost
     * the FIFO thread ~60% of its time. Only 48 bytes of epilogue come from dst. */
    memcpy(hp + 8192, epi, 48);                 /* posscale, posoffset (un-jittered), branch -- v181: from the local copy */
    FM_PH(FMP_KEY);

    /* v177: match last frame's draw by CONSTANTS among draws with the same
     * program/mesh/material. York draws thousands of repeated meshes (grass,
     * debris, props: 4000 of 4700 scene draws share their key with others) and
     * the game re-orders them as the view moves, so "the nth such draw" paired
     * different instances -> wrong motion -> distant things shimmered under FSR.
     * Signature: 6 of the program's constant rows, evenly spread (world matrix
     * rows differ between instances; the camera's are shared). */
    float* sig = s_fsr_sig[ring][slot];
    u32 rows[512]; u32 nr = 0;
    {
      if (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n && s_d3d.vp_vs[vs_idx].crun_n) {   /* v184f: c_all programs too */
          const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
          for (u32 r = 0; r < ve->crun_n && nr < 512; r++)
              for (u32 k = 0; k < ve->crun[r][1] && nr < 512; k++) rows[nr++] = ve->crun[r][0] + k;
      } else for (u32 k = 0; k < 16; k++) rows[nr++] = k;
      FM_PH(FMP_ROWS);
      /* v184g: learn, per program, which rows differ from one draw to the
       * next (per-instance world transform, colours) and put those first in
       * the signature; rows shared by every instance (the camera) only fill
       * what is left. Sampling missed a world row (e.g. the one holding x
       * translation) and instances of a piece paired with each other. */
      /* v184h: exact identity first. hfull = every row the program reads
       * (a still camera: a static instance matches itself exactly). hvar =
       * only the rows seen to differ between draws of this program within a
       * frame (per-instance world transform, colour): unchanged for a static
       * instance even while the camera moves. Sampled rows (sig) are only the
       * fallback for things that really move. */
      u64 hf = 0xCBF29CE484222325ull, hv = 0xCBF29CE484222325ull; int nv = 0;
      const u8* vary = NULL;
      FsrHMemo* hm = NULL; u32 vh = 0; int memo = 0;   /* RSX_FSR_FASTMATCH: the hashes of the program's previous draw */
      if (vs_idx >= 0 && vs_idx < FSR_VARY_VS) {
          u8* vy = s_fsr_vary[vs_idx];
          const u32 bk = fr & 1u; float* last = s_fsr_bank[bk][vs_idx];
          const int same = s_fsr_bankf[bk][vs_idx] == fr + 1u; s_fsr_bankf[bk][vs_idx] = fr + 1u;
          if (same && s_fsr_multi[vs_idx] < 255u) s_fsr_multi[vs_idx]++;
          hm = &s_fsr_hmemo[vs_idx]; vh = vs_idx < s_d3d.vp_vs_n ? s_d3d.vp_vs[vs_idx].hash : 0xFFFFFFFFu;
          if (fm && same && hm->tag == fr + 1u && hm->nr == nr && hm->vh == vh) {
              /* last = that draw's rows and vy is as it left it: no row differs -> its hf / hv / nv */
              int diff = 0;
              for (u32 i = 0; i < nr; i++) {
                  const u32 r = rows[i];
                  if (memcmp(last + r * 4, csrc + (size_t)r * 16, 16)) { vy[r] = 1; memcpy(last + r * 4, csrc + (size_t)r * 16, 16); diff = 1; }
              }
              memo = !diff;
          } else
          for (u32 i = 0; i < nr; i++) {
              const u32 r = rows[i];
              if (!same) memcpy(last + r * 4, csrc + (size_t)r * 16, 16);
              else if (memcmp(last + r * 4, csrc + (size_t)r * 16, 16)) { vy[r] = 1; memcpy(last + r * 4, csrc + (size_t)r * 16, 16); }
          }
          vary = vy;
      }
      if (memo) { hf = hm->hf; hv = hm->hv; nv = hm->nv; }
      else
      for (u32 i = 0; i < nr; i++) {
          const u32 r = rows[i]; const u64* q = (const u64*)(csrc + (size_t)r * 16);
          hf = (hf ^ q[0]) * 0x100000001B3ull; hf = (hf ^ q[1]) * 0x100000001B3ull;
          if (vary && vary[r]) { hv = (hv ^ q[0]) * 0x100000001B3ull; hv = (hv ^ q[1]) * 0x100000001B3ull; hv ^= r; nv++; }
      }
      if (fmv && hm) {   /* RSX_FSR_FASTMATCH=2: the full hash, compared */
          const u64 v0 = __rdtsc();
          u64 rf = 0xCBF29CE484222325ull, rv = 0xCBF29CE484222325ull; int rn = 0;
          for (u32 i = 0; i < nr; i++) {
              const u32 r = rows[i]; const u64* q = (const u64*)(csrc + (size_t)r * 16);
              rf = (rf ^ q[0]) * 0x100000001B3ull; rf = (rf ^ q[1]) * 0x100000001B3ull;
              if (vary && vary[r]) { rv = (rv ^ q[0]) * 0x100000001B3ull; rv = (rv ^ q[1]) * 0x100000001B3ull; rv ^= r; rn++; }
          }
          s_fm_hash_n++; if (memo) s_fm_memo_n++;
          if (rf != hf || rn != nv || (rn && rv != hv)) s_fm_hash_bad++;
          const u64 dv = __rdtsc() - v0; s_fm_vcyc += dv; s_fm_t += dv;
      }
      if (hm) { hm->tag = fr + 1u; hm->nr = nr; hm->vh = vh; hm->hf = hf; hm->hv = hv; hm->nv = nv; }
      s_fsr_hfull[ring][slot] = hf; s_fsr_hvar[ring][slot] = nv ? hv : 0;
      { const int pm2 = s_fsr_map_cur ^ 1;
        fsr_pf(s_fsr_exf[pm2], fsr_mix(h, hf)); fsr_pf(s_fsr_exf[s_fsr_map_cur], fsr_mix(h, hf));
        if (nv) { fsr_pf(s_fsr_exv[pm2], fsr_mix(h, hv) ^ 1u); fsr_pf(s_fsr_exv[s_fsr_map_cur], fsr_mix(h, hv) ^ 1u); } }
      for (u32 q = 0; q < FSR_SIG_ROWS; q++) {
          const u32 row = nr ? rows[(u32)(((u64)q * nr) / FSR_SIG_ROWS)] : 0u;
          memcpy(sig + q * 4, csrc + (size_t)row * 16, 16);
      }
      FM_PH(FMP_HASH);
    }
    u64 prev_off = cur_off;                     /* no match: "did not move" */
    dr->fsr_mt = 0; dr->fsr_chain = 0; dr->fsr_bd = -1.0f; dr->fsr_slot = slot; dr->fsr_pslot = 0xFFFFFFFFu;
    dr->fsr_why = 0; dr->fsr_o[0] = dr->fsr_o[1] = dr->fsr_o[2] = 0.0f; dr->fsr_vm = 0;
    int mvw = 0;   /* why camera-only (MVWS_* << 4 | MVW_*) */
    const int pm = s_fsr_map_cur ^ 1;
    FsrMapE* ce = fsr_find(s_fsr_map[s_fsr_map_cur], s_fsr_map_gen[s_fsr_map_cur], h, 1);
    const u32 ord = ce ? ce->n++ : 0xFFFFFFFFu;
    const int objmv = fsr_objmv();
    int kn = 0;   /* fsr_key_near: 2 = this key is view-attached (weapon / arms), 1 = not, 0 = unknown */
    if (ce && objmv == 1 && fsr_mv_rematch_on() && fsr_mv_viewlock_on() && fsr_vm_w() > 0.0f && !R1L('b')) {   /* R1_LIVE b: 6b84476 */
        if (ord == 0) {
            const FsrMapE* pe = s_fsr_map_frame[pm] == fr - 1u ? fsr_find(s_fsr_map[pm], s_fsr_map_gen[pm], h, 0) : NULL;
            u8 v = pe ? pe->vn : 0;
            if (!v || ((fr + (u32)(h >> 40)) & 63u) == 0u) v = fsr_key_near(vs_idx, csrc, epi, fr);
            ce->vn = v;
        }
        kn = ce->vn;
        if (kn == 2 && ord == 0 && fsr_mv_viewstill_on()) fsr_va_note(vs_idx, csrc, epi, fr);
    }
    int nokey = 0;   /* the key had no draw last frame (new object, or its material changed) */
    if (objmv && s_fsr_map_frame[pm] != fr - 1u) s_r1l_nohist++;
    if (objmv && s_fsr_map_frame[pm] == fr - 1u) {
        FsrMapE* e = fsr_find(s_fsr_map[pm], s_fsr_map_gen[pm], h, 0);
        nokey = !e || !e->val;
        if (e) {
            const u32 pr = (fr - 1u) % FSR_RING;
            u32 best = 0xFFFFFFFFu; float bd = 3.0e38f; int n = 0;
            { const u64 hf = s_fsr_hfull[ring][slot], hv = s_fsr_hvar[ring][slot];
              u32 bv = 0xFFFFFFFFu; int nn = 0;
              { const FsrMapE* xf = fsr_find(s_fsr_exf[pm], s_fsr_map_gen[pm], fsr_mix(h, hf), 0);
                if (xf && xf->val) best = xf->val - 1u;
                else if (hv) { const FsrMapE* xv = fsr_find(s_fsr_exv[pm], s_fsr_map_gen[pm], fsr_mix(h, hv) ^ 1u, 0);
                               if (xv && xv->val) bv = xv->val - 1u; } }
              dr->fsr_chain = (u16)nn; dr->fsr_mt = best != 0xFFFFFFFFu ? 1 : 0;
              if (best == 0xFFFFFFFFu) { best = bv; if (bv != 0xFFFFFFFFu) dr->fsr_mt = 2; }
              if (best != 0xFFFFFFFFu) { bd = 0.0f; n = 1 << 20; s_fsr_st_exact++; } }
            if (best == 0xFFFFFFFFu && ord != 0xFFFFFFFFu) {   /* v189: same-ordinal instance first */
                const FsrMapE* xo = fsr_find(s_fsr_ord[pm], s_fsr_map_gen[pm], fsr_mix(h, ord) ^ 2u, 0);
                if (xo && xo->val) {
                    const u32 c = xo->val - 1u; const float* ps = s_fsr_sig[pr][c];
                    float dsum = 0.0f, mag = 0.0f;
                    for (u32 k = 0; k < FSR_SIG_ROWS * 4; k++) {
                        const float df = ps[k] - sig[k]; dsum += df < 0.0f ? -df : df;
                        mag += sig[k] < 0.0f ? -sig[k] : sig[k];
                    }
                    /* RSX_DLSS_MATCH_ORD: accept the same-ordinal candidate outright
                     * only within this relative distance (old 0.02). Default 0: it is
                     * only a seed and the 32 nearest-by-constants still compete, so a
                     * reordered row of identical props (parked cars) can't pair car N
                     * with car N+1 whenever the camera moves (wrong motion = boiling). */
                    static float ot = -1.0f;
                    if (ot < 0.0f) { const char* oe = getenv("RSX_DLSS_MATCH_ORD"); ot = oe ? (float)atof(oe) : 0.0f; if (!(ot >= 0.0f)) ot = 0.0f; }
                    if (dsum == dsum) { best = c; bd = dsum; if (dsum <= ot * mag) n = 1 << 20; else n = 32; }
                }
            }
            const float ratio = fsr_match_ratio();
            float bd2 = 3.0e38f;   /* nearest distinct runner-up (an identical signature is the same draw drawn twice) */
            const int searched = n < 64;
            FM_PH(FMP_LOOKUP);
            if (fm) {   /* RSX_FSR_FASTMATCH */
                const u32 head = e->val ? e->val - 1u : 0xFFFFFFFFu;
                const float (*sigs)[FSR_SIG_ROWS * 4] = (const float (*)[FSR_SIG_ROWS * 4])s_fsr_sig[pr];
                const u32 b0 = best; const float d0 = bd, d20 = bd2;
                fsr_chain_fast(head, s_fsr_next[pr], sigs, sig, ratio, n, &best, &bd, &bd2);
                if (fmv && searched) {   /* =2: the old loop on the same inputs, compared bit for bit */
                    const u64 v0 = __rdtsc();
                    u32 rb = b0; float rd = d0, rd2 = d20;
                    fsr_chain_ref(head, s_fsr_next[pr], sigs, sig, ratio, n, &rb, &rd, &rd2);
                    s_fm_chain_n++;
                    if (rb != best || memcmp(&rd, &bd, 4) || memcmp(&rd2, &bd2, 4)) s_fm_chain_bad++;
                    const u64 dv = __rdtsc() - v0; s_fm_vcyc += dv; s_fm_t += dv;
                }
            } else
            for (u32 c = e->val ? e->val - 1u : 0xFFFFFFFFu; c != 0xFFFFFFFFu && n < 64; c = s_fsr_next[pr][c], n++) {   /* v184j: 256 -> 64 */
                const float* ps = s_fsr_sig[pr][c]; float dsum = 0.0f;
                const float lim = ratio > 0.0f ? bd2 : bd;
                for (u32 k = 0; k < FSR_SIG_ROWS * 4; k += 4) {
                    for (u32 j = 0; j < 4; j++) { const float df = ps[k + j] - sig[k + j]; dsum += df < 0.0f ? -df : df; }
                    if (dsum >= lim) break;   /* v184e: can't win (nor be the runner-up) */
                }
                if (!(dsum == dsum)) continue;
                if (rfom_nn_feed(dsum, &bd, &bd2)) { best = c; if (dsum == 0.0f) break; }
            }
            FM_PH(FMP_CHAIN);
            /* RSX_DLSS_MATCH_RATIO: a nearest-by-constants match whose runner-up (another instance of the same
             * program/mesh/material) is nearly as close is a guess -- during a turn, repeated building pieces
             * (York arches, pillars) pair with their neighbour and the whole piece gets that neighbour's motion
             * (a doubled block in generated frames). Such draws drop the match and take their own exact camera-only
             * motion (fsr_cam_prev, below), else the camera fill. RSX_DLSS_AMBIG_KEEP=1: keep it as mt 5 instead
             * (camera fill if this frame has a camera, else the guessed match -- r1_fg12; regressed the York doorway). */
            if (searched && best != 0xFFFFFFFFu && !dr->fsr_mt) {
                /* the signature also samples the shared rows (camera / projection), whose change since last frame
                 * adds the same term to every candidate's distance; only the per-instance rest is compared */
                float cshared = 0.0f;
                if (vs_idx >= 0 && vs_idx < FSR_VARY_VS && nr) {
                    const u8* vy = s_fsr_vary[vs_idx]; const float* ps = s_fsr_sig[pr][best];
                    for (u32 q = 0; q < FSR_SIG_ROWS; q++) {
                        if (vy[rows[(u32)(((u64)q * nr) / FSR_SIG_ROWS)]]) continue;
                        for (u32 j = 0; j < 4; j++) { const float df = ps[q * 4 + j] - sig[q * 4 + j]; cshared += df < 0.0f ? -df : df; }
                    }
                }
                int common = 0;   /* RSX_DLSS_MATCH_COMMON: the per-instance distance is the program's camera term */
                if (vs_idx >= 0 && vs_idx < FSR_VARY_VS && fsr_match_common()) {
                    const float inst = bd - (cshared < bd ? cshared : bd);
                    common = rfom_nn_common_hit(&s_fsr_common[vs_idx], fr, inst, 3u);
                    rfom_nn_common_feed(&s_fsr_common[vs_idx], fr, inst);
                }
                if (bd2 < 3.0e38f && rfom_nn_ambiguous_c(bd, bd2, cshared, ratio)) {
                  if (common) { s_fsr_st_common++; s_fgd_common++; }
                  else {
                    static int keep = -1;
                    if (keep < 0) { keep = dlss_env_i("RSX_DLSS_AMBIG_KEEP", 0, 0, 1);
                                    fprintf(stderr, "[DLSS] ambiguous matches: %s%c", keep ? "kept, camera fill (RSX_DLSS_AMBIG_KEEP=1)"
                                                                                          : "per-draw camera motion (RSX_DLSS_AMBIG_KEEP=1: keep)", 10); }
                    s_fsr_st_amb++;
                    const int vmn = fsr_vm_near(vs_idx, csrc, fr);
                    if (vmn) s_fsr_st_vm++;
                    const int act = rfom_nn_ambig_action(1, keep, vmn);
                    if (act == 5) dr->fsr_mt = 5;
                    else if (act < 0) {
                        best = 0xFFFFFFFFu;
                        if (fsr_mv_rematch_on()) {   /* RSX_DLSS_MV_REMATCH: which candidate is it, by screen position */
                            u32 cd[4]; int vl = 0;
                            const int nc = fsr_chain_topk(e->val ? e->val - 1u : 0xFFFFFFFFu, s_fsr_next[pr],
                                                          (const float (*)[FSR_SIG_ROWS * 4])s_fsr_sig[pr], sig, cd, 4);
                            const int r = fsr_rematch(vs_idx, csrc, epi, rows, nr, fr, ring, slot, cd, nc, 0.5, &vl, kn);
                            if (r >= 0) { best = cd[r]; dr->fsr_mt = vl ? 7 : 6; s_mvr_st[vl ? MVR_RM_VL : MVR_RM_OK]++; }
                            else mvw = MVWS_AMBIG << 4 | s_rm_why;
                        } else mvw = MVWS_AMBIG << 4 | MVW_OFF;
                        if (best == 0xFFFFFFFFu) s_mvr_st[MVR_AMB_DROP]++;
                    }
                  }
                }
            }
            if (best != 0xFFFFFFFFu) { prev_off = ((u64)pr * s_fsr_slots + best) * FSR_HIST_STRIDE; s_fsr_st_match++;
                                       if (!dr->fsr_mt) dr->fsr_mt = 3; dr->fsr_bd = bd; dr->fsr_pslot = best; }
        }
    }
    FM_PH(FMP_AMBIG);
    if (prev_off == cur_off && nokey && loose) {   /* RSX_DLSS_MV_LOOSE: same program and mesh, another material */
        const int lpm = s_fsr_map_cur ^ 1;
        const FsrMapE* le = fsr_find(s_fsr_lmap[lpm], s_fsr_map_gen[lpm], hl, 0);
        if (le && le->val) {
            const u32 pr = (fr - 1u) % FSR_RING;
            u32 cd[4]; int vl = 0;
            const int nc = fsr_chain_topk(le->val - 1u, s_fsr_lnext[pr], (const float (*)[FSR_SIG_ROWS * 4])s_fsr_sig[pr], sig, cd, 4);
            const int r = fsr_rematch(vs_idx, csrc, epi, rows, nr, fr, ring, slot, cd, nc, 0.05, &vl, kn);
            if (r >= 0) { prev_off = ((u64)pr * s_fsr_slots + cd[r]) * FSR_HIST_STRIDE; dr->fsr_mt = 8; dr->fsr_pslot = cd[r];
                          s_fsr_st_match++; s_mvr_st[MVR_LOOSE_OK]++; }
            else { s_mvr_st[MVR_LOOSE_FAIL]++; mvw = MVWS_LOOSE << 4 | s_rm_why; }
        } else mvw = MVWS_NOLOOSE << 4;
    } else if (prev_off == cur_off && nokey) mvw = MVWS_NOLOOSE << 4 | MVW_OFF;
    if (prev_off == cur_off && objmv == 1 && kn != 1 && fsr_vm_w() > 0.0f && fsr_mv_viewstill_on() &&
        fsr_va_still(vs_idx, csrc, epi, fr, kn)) {   /* RSX_DLSS_MV_VIEWSTILL: followed the view, zero screen motion */
        dr->fsr_mt = 7; s_mvr_st[MVR_VA_STILL]++;
    } else if (prev_off == cur_off && objmv != 2) {   /* no previous-frame match: camera motion, not "did not move" */
        s_fsr_cp_still = 0;
        const u64 co = fsr_cam_prev(vs_idx, csrc, epi, rows, nr, fr, ring);
        if (co != ~0ull) { prev_off = co; dr->fsr_mt = 4; s_fsr_st_cam++; }
        else if (s_fsr_cp_still) dr->fsr_chain |= 0x8000u;   /* diag: camera-only motion is exactly zero (camera still) */
    }
    FM_PH(FMP_FALLBACK);
    if ((dr->fsr_mt == 0 || dr->fsr_mt == 4) && objmv == 1 && (port_stats_log() || s_r1l_on)) {   /* what is still camera-only */
        s_mvr_st[dr->fsr_mt == 4 ? MVR_CAM_SPLIT : MVR_CAM_FILL]++;
        if (!mvw) mvw = MVWS_OTHER << 4;
        if (nokey) s_mvr_st[MVR_NOKEY]++;
        if (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n && s_d3d.vp_vs[vs_idx].ucode && s_d3d.vp_vs[vs_idx].ucode_n) {
            const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
            CamProg* pg = fsr_cam_prog(ve);
            fsr_prog_st(ve, pg, csrc);
            s_mvr_st[pg->pk == 2 ? MVR_CO_NOEVAL : pg->st == 1 ? MVR_CO_RIGID : MVR_CO_SKIN]++;
            static u32 nf, nn;   /* near-the-eye probes: at most 512 a frame */
            if (nf != fr) { nf = fr; nn = 0; }
            if (pg->pk != 2 && nn < 512u) {
                nn++;
                float o[4], q[4];
                if (fsr_probe(ve, pg, (const float*)csrc, epi, 0, o, q) && (o[0] != 0.0f || o[1] != 0.0f || o[2] != 0.0f || o[3] != 0.0f)) {
                    const float w = o[3];
                    s_mvn_w[!(w >= 0.0f) ? 0 : w < 0.5f ? 1 : w < 1.0f ? 2 : w < 2.0f ? 3 : w < 5.0f ? 4 : w < 20.0f ? 5 : 6]++;
                    if (rfom_viewmodel_near(o[0], o[1], o[3], fsr_vm_w() > 0.0f ? fsr_vm_w() : 1.0f)) {
                        s_mvr_st[MVR_CO_NEAR]++;
                        s_mvn_st[(mvw >> 4) % MVWS_N][(mvw & 15) % MVW_N]++;
                    }
                }
            }
        } else s_mvr_st[MVR_CO_UNK]++;
    }
    if (dr->fsr_mt == 0 || dr->fsr_mt == 4) dr->fsr_why = (u8)(mvw ? mvw : MVWS_OTHER << 4);
    FM_PH(FMP_DIAG);
    if (fsr_mv_diag() && vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n && s_d3d.vp_vs[vs_idx].ucode && s_d3d.vp_vs[vs_idx].ucode_n) {
        static u32 df, dn;   /* RSX_DLSS_MV_DIAG: every draw's origin, at most 4096 a frame */
        if (df != fr) { df = fr; dn = 0; }
        const VPVSEntry* ve = &s_d3d.vp_vs[vs_idx];
        CamProg* pg = fsr_cam_prog(ve);
        if (pg->pk != 2 && dn < 4096u) {
            dn++;
            fsr_prog_st(ve, pg, csrc);
            float o[4], q[4];
            if (fsr_probe(ve, pg, (const float*)csrc, epi, 0, o, q)) { dr->fsr_o[0] = o[0]; dr->fsr_o[1] = o[1]; dr->fsr_o[2] = o[3]; }
        }
    }
    { const u64 hf = s_fsr_hfull[ring][slot], hv = s_fsr_hvar[ring][slot];   /* v189 exact tables */
      FsrMapE* xf = fsr_find(s_fsr_exf[s_fsr_map_cur], s_fsr_map_gen[s_fsr_map_cur], fsr_mix(h, hf), 1);
      if (xf) xf->val = slot + 1u;
      if (hv) { FsrMapE* xv = fsr_find(s_fsr_exv[s_fsr_map_cur], s_fsr_map_gen[s_fsr_map_cur], fsr_mix(h, hv) ^ 1u, 1);
                if (xv) xv->val = slot + 1u; } }
    if (ord != 0xFFFFFFFFu) { FsrMapE* xo = fsr_find(s_fsr_ord[s_fsr_map_cur], s_fsr_map_gen[s_fsr_map_cur], fsr_mix(h, ord) ^ 2u, 1);
                              if (xo) xo->val = slot + 1u; }
    if (ce) {   /* push this slot onto the key's chain (val = head + 1, 0 = empty) */
        s_fsr_next[ring][slot] = ce->val ? ce->val - 1u : 0xFFFFFFFFu;
        ce->val = slot + 1u;
    }
    if (loose) {   /* and onto the loose identity's chain */
        FsrMapE* le = fsr_find(s_fsr_lmap[s_fsr_map_cur], s_fsr_map_gen[s_fsr_map_cur], hl, 1);
        if (le) { s_fsr_lnext[ring][slot] = le->val ? le->val - 1u : 0xFFFFFFFFu; le->val = slot + 1u; }
        else s_fsr_lnext[ring][slot] = 0xFFFFFFFFu;
    }

    float jx, jy; fsr_jitter(fr, uf, &jx, &jy);
    const float nx = 2.0f * jx / ((float)SC(s_d3d.width) * uf), ny = -2.0f * jy / ((float)SC(s_d3d.height) * uf);
    float* vpx = (float*)(dst + 8192);
    vpx[4] = epi[4] + nx; vpx[5] = epi[5] + ny;   /* v181: write only (dst is write-combined) */
    dr->fsr = 1; dr->fsr_frame = fr; dr->fsr_prev = (u32)prev_off; dr->fsr_jnx = nx; dr->fsr_jny = ny;
    dr->fsr_vm = (u8)(dr->fsr_mt == 7 || (kn == 2 && (!fsr_vmk_env() || fsr_mblur() <= 0 || fsr_vm_fresh(vs_idx, csrc, epi, fr))));
    if (dlss_cam_exact()) {
        CamFrame* cf = cam_frame(fr);
        cf->jnx = nx; cf->jny = ny;
        cam_note(dr, vs_idx, csrc, epi, rows, nr, fr, cf);
    }
    FM_PH(FMP_TAIL);
}
/* FIFO thread, once per presented frame. */
static void fsr_record_frame_end(void)
{
    FsrMmd* e = mm_rt_on() ? mmd_new(0) : NULL;   /* R1_MM_RENDER_THREAD: in order, on the render thread */
    if (e) { e->kind = 1; e->fr = s_fsr_rec_frame; if (s_mm_thread) mmd_publish(T_DRAWS == s_draws_buf[1]); }
    else fsr_fm_frame_end(s_fsr_rec_frame);
    { const float n = g_up_next; if (n > 0.0f && n <= 1.0f && n != g_up_frac) g_up_frac = n; }   /* between frames: one share per frame */
    s_fsr_rec_frame++;
}

/* ======================= render-thread side ============================= */
static HMODULE s_ffx_dll; static int s_ffx_dll_fail;
static PfnFfxCreateContext  p_ffxCreateContext;
static PfnFfxDestroyContext p_ffxDestroyContext;
static PfnFfxDispatch       p_ffxDispatch;
static PfnFfxQuery          p_ffxQuery;
static ffxContext s_fsr_ctx; static u32 s_fsr_cw, s_fsr_ch; static int s_fsr_ctx_fail;
static ID3D12Resource *s_fsr_mv, *s_fsr_z, *s_fsr_out;
static D3D12_RESOURCE_STATES s_fsr_mv_st, s_fsr_z_st, s_fsr_out_st;
/* v189: reactive mask (R8): blended draws (leaves, smoke, sparks) mark where FSR
 * should lean on the current frame instead of history. They write no motion or
 * depth, so with no mask a tree's leaves reprojected with the sky behind them and
 * smeared up close. RSX_FSR_REACTIVE=<0..1> value written (default 0.6, 0 = off). */
static ID3D12Resource *s_fsr_rx; static D3D12_RESOURCE_STATES s_fsr_rx_st;
static float fsr_rx_val(void) { static float v = -1.0f; if (v < 0.0f) { const char* e = getenv("RSX_FSR_REACTIVE"); v = e ? (float)atof(e) : 0.6f; if (v < 0.0f) v = 0.0f; if (v > 1.0f) v = 1.0f; } return v; }
static ID3D12DescriptorHeap* s_fsr_rtv_heap;
static ID3D12RootSignature* s_mv_rs; static ID3DBlob* s_mv_ps; static ID3DBlob* s_rx_ps; static ID3DBlob* s_mvc_ps; static int s_mv_init_fail;
static int s_fsr_slot = -1;          /* off_rt slot of the frame's jittered scene */
static u32 s_fsr_frame_r;            /* record frame number of the scene being built */
static int s_fsr_mv_started, s_fsr_done;
/* PORT_MBLUR weapon mask (R8, render size): the view-attached draws (dr->fsr_vm) re-drawn with the motion pass's
 * vertex programs and depth test, after it and only while motion blur is on; the motion / depth / reactive targets
 * (upscaler and frame-generation inputs) are never touched. s_fsr_vmk_fr: record frame + 1 it was cleared for. */
static ID3D12Resource* s_fsr_vmk; static D3D12_RESOURCE_STATES s_fsr_vmk_st; static ID3D12DescriptorHeap* s_fsr_vmk_rtv;
static u32 s_fsr_vmk_w, s_fsr_vmk_h, s_fsr_vmk_fr; static ID3DBlob* s_vmk_ps; static int s_vmk_fail;
static int fsr_mblur(void);
/* RSX_LOD_BIAS_SCENE=1 (default): the upscaler's negative texture LOD bias only for the draws that
 * render at the reduced scale (scene draws before this frame's FSR/DLSS/XeSS pass, the same test as the
 * viewport reduction). HUD, post-processing, shadow and other targets, and the scene after the upscaler,
 * render at the output resolution, so the bias only made their mipmapped textures one mip too sharp
 * (R2/R3 scope the bias to the scene the same way). A bias set by hand (RSX_LOD_BIAS /
 * PORT_UPSCALE_LOD_BIAS = a number) still applies everywhere. 0 = every guest sampler (old). */
static float fsr_draw_lod_bias(const D3D12DrawRecord* dr, float bias)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("RSX_LOD_BIAS_SCENE");
        on = (e && *e) ? (atoi(e) > 0) : 1;
        if (on) {
            const pdq_lod_cfg c = pdq_lod_parse(getenv("PORT_UPSCALE_LOD_BIAS"));
            const char* b = getenv("RSX_LOD_BIAS");
            if (c.mode == PDQ_LOD_FIXED || (c.mode == PDQ_LOD_UNSET && b && *b && _stricmp(b, "auto"))) on = 0;
        }
    }
    if (!on || bias >= 0.0f) return bias;
    const int reduced = dr && dr->fsr_up > 0.0f && dr->fsr_up < 1.0f && fsr_mode() &&
                        !(s_fsr_done && dr->fsr_frame == s_fsr_frame_r);
    return reduced ? bias : 0.0f;
}
static u32 s_fsr_last_frame;         /* last frame dispatched (reset on discontinuity) */
static u32 s_fsr_cnt[MAX_OFF_RTS];   /* scene pick: display-sized draws per slot this frame */
static LARGE_INTEGER s_fsr_t_last;

/* ---- NVIDIA DLAA through rfom_dlss.dll (RSX_FSR=2) ---- */
typedef void (*RfomDlssLog)(const char*);
static HMODULE s_dlss_dll; static int s_dlss_fail, s_dlss_on, s_dlss_need, s_dlss_bad;
static u32 s_dlss_rw, s_dlss_rh;     /* render size the DLSS feature was made for */
static float s_fsr_up_r;             /* render thread: upscale share of the scene being built */
/* RFOM_DLSS_CAM render side (see dlss_cam_exact): the motion / depth targets are
 * cleared to the depth sentinel 4.0 ("no draw wrote here"), draws without a
 * previous-frame match write -1 - depth ("camera motion, at this depth"), ambiguous
 * matches -3 - depth (camera motion if any, else their own), and the camera fill
 * (cam_fill, before the upscaler) decodes them all back to a depth in 0..1. */
static int s_cf_armed;                            /* this frame's targets carry the sentinels */
static int cf_init(void);
static int s_cf_zi = -1, s_cf_rti = -1; static u32 s_cf_zoff;   /* the scene depth the motion pass tested against */
static int  (*p_dlss_init)(ID3D12Device*, const wchar_t*, RfomDlssLog);
static int  (*p_dlss_create)(ID3D12GraphicsCommandList*, unsigned, unsigned, unsigned, unsigned, int, unsigned);
static int  (*p_dlss_eval)(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                           float, float, float, float, int, float);
/* optional (rfom_dlss.dll from this build on): rfom_dlss_eval + the bias-current-colour mask */
static int  (*p_dlss_eval2)(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                            float, float, float, float, int, float, ID3D12Resource*);
static void (*p_dlss_release)(void);
static int  (*p_dlss_subrect)(unsigned, unsigned);   /* optional (RSX_DYN_RES): evaluate a smaller corner, same feature */
static u32 s_dlss_sw, s_dlss_sh;                     /* the sub-rect last set */
static void dlss_log(const char* m) { fprintf(stderr, "[DLSS] %s%c", m, 10); }
static int dlss_load_impl(void);
/* NGX initialisation takes ~5 s on a cold start (driver feature discovery).
 * Done lazily at the first upscaled frame it ran on the render thread exactly
 * when the first cutscene started: the PPU blocked on the RSX, the movie audio
 * (cellAudio, its own clock) kept going and the picture came back ~5 s behind.
 * RFOM_DLSS_EARLY_INIT: 1 (default) = start it on a worker thread as soon as the
 * D3D12 device exists (boot logos / loading screen), the first frame that needs
 * it only waits for whatever is left; 2 = synchronously at device creation;
 * 0 = the old lazy init. */
static HANDLE s_dlss_early_th; static volatile LONG s_dlss_early_res = -1;
/* RFOM_DLSS_PRECREATE (default 1): the DLSS feature creation (~1 s: NGX loads
 * and builds the model) ran on the render thread at the first upscaled frame,
 * a visible hitch at the start of the first level. The early-init thread now
 * also creates the feature for the sizes and preset this program used last
 * time (shadercache\dlss_feature_<program>.txt, written at every creation on
 * the render thread) on its own command list; the first dispatch adopts it
 * when render size, output size and preset all match, otherwise it creates
 * its own exactly as before. 0 = the old lazy creation only. */
static int s_dlss_pre_ok; static u32 s_dlss_pre[5];   /* rw rh ow oh preset of the pre-created feature */
static int dlss_preset_env(void);
static int dlss_preset_once(void) { static int pr = -2; if (pr == -2) pr = dlss_preset_env(); return pr; }
static const char* dlss_hist_path(void)
{
    const char* bp = getenv("PS3_BOOT_PATH");
    return (bp && strstr(bp, "game.self")) ? "shadercache\\dlss_feature_game.txt" : "shadercache\\dlss_feature_fe.txt";
}
static int dlss_hist_read(u32 v[5])
{
    FILE* f = fopen(dlss_hist_path(), "rb");
    if (!f) return 0;
    unsigned a[5];
    const int n = fscanf(f, "%u %u %u %u %u", &a[0], &a[1], &a[2], &a[3], &a[4]);
    fclose(f);
    if (n != 5) return 0;
    for (int i = 0; i < 4; i++) if (!a[i] || a[i] > 16384u) return 0;
    for (int i = 0; i < 5; i++) v[i] = a[i];
    return 1;
}
static void dlss_hist_save(u32 rw, u32 rh, u32 ow, u32 oh, u32 pr)
{
    u32 old[5]; const u32 now[5] = { rw, rh, ow, oh, pr };
    if (dlss_hist_read(old) && !memcmp(old, now, sizeof old)) return;
    CreateDirectoryA("shadercache", NULL);
    FILE* f = fopen(dlss_hist_path(), "wb");
    if (f) { fprintf(f, "%u %u %u %u %u\n", rw, rh, ow, oh, pr); fclose(f); }
}
static int dlss_precreate_on(void)
{
    static int m = -1;
    if (m < 0) { const char* e = getenv("RFOM_DLSS_PRECREATE"); m = e ? (atoi(e) != 0) : 1; }
    return m;
}
static void dlss_precreate(void)
{
    u32 v[5];
    if (!dlss_precreate_on() || !s_d3d.device || !s_d3d.cmd_queue || !dlss_hist_read(v)) return;
    const int pr = dlss_preset_once();
    if ((u32)pr != v[4]) {
        fprintf(stderr, "[DLSS] preset changed since the last run (%u -> %d): feature not pre-created%c", v[4], pr, 10);
        return;
    }
    ID3D12Device* d = s_d3d.device;
    ID3D12CommandAllocator* ca = NULL; ID3D12GraphicsCommandList* cl = NULL; ID3D12Fence* fe = NULL; HANDLE ev = NULL;
    LARGE_INTEGER qf, a, b; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&a);
    int ok = 0;
    if (SUCCEEDED(d->lpVtbl->CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**)&ca)) &&
        SUCCEEDED(d->lpVtbl->CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, ca, NULL, &IID_ID3D12GraphicsCommandList, (void**)&cl)) &&
        SUCCEEDED(d->lpVtbl->CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&fe)) &&
        (ev = CreateEventA(NULL, FALSE, FALSE, NULL)) != NULL) {
        const int made = p_dlss_create(cl, v[0], v[1], v[2], v[3], 0, v[4]);
        if (SUCCEEDED(cl->lpVtbl->Close(cl)) && made) {
            ID3D12CommandList* lists[1] = { (ID3D12CommandList*)cl };
            s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, lists);
            if (SUCCEEDED(s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, fe, 1))) {
                if (fe->lpVtbl->GetCompletedValue(fe) < 1 && SUCCEEDED(fe->lpVtbl->SetEventOnCompletion(fe, 1, ev)))
                    WaitForSingleObject(ev, INFINITE);
                ok = fe->lpVtbl->GetCompletedValue(fe) >= 1;
            }
        }
    }
    if (ev) CloseHandle(ev);
    if (fe) fe->lpVtbl->Release(fe);
    if (cl) cl->lpVtbl->Release(cl);
    if (ca) ca->lpVtbl->Release(ca);
    QueryPerformanceCounter(&b);
    if (ok) { memcpy(s_dlss_pre, v, sizeof s_dlss_pre); s_dlss_pre_ok = 1; }
    fprintf(stderr, "[DLSS] feature %s off the render thread in %.0f ms (%ux%u -> %ux%u, preset %u; RFOM_DLSS_PRECREATE=0 = old)%c",
            ok ? "pre-created" : "pre-creation failed", (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)qf.QuadPart,
            v[0], v[1], v[2], v[3], v[4], 10);
}
static DWORD WINAPI dlss_early_thread(LPVOID p)
{
    (void)p;
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    const int r = dlss_load_impl();
    QueryPerformanceCounter(&b);
    fprintf(stderr, "[DLSS] early init %s in %.0f ms%c", r ? "done" : "failed",
            (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart, 10);
    if (r) dlss_precreate();
    InterlockedExchange(&s_dlss_early_res, r);
    return 0;
}
/* RFOM_DLSS_PANEL_WAIT (default 0 = off, the old behaviour): when the start-up
 * shader precompile panel was shown, keep it up ("Initialising DLSS") until
 * the early NGX init and feature pre-creation are done, so their remainder
 * cannot land on the first frames. 1 = only when the precompile was forced by
 * a GPU/driver change (NGX init is slowest then), 2 = whenever the panel ran.
 * Only waits when this program has used DLSS before (a feature history). */
static void dlss_early_wait_panel(int forced)
{
    static int m = -1;
    if (m < 0) { const char* e = getenv("RFOM_DLSS_PANEL_WAIT"); m = e ? atoi(e) : 0; if (m < 0 || m > 2) m = 0; }
    if (!m || (m == 1 && !forced) || !s_dlss_early_th) return;
    u32 v[5]; if (!dlss_hist_read(v)) return;
    LARGE_INTEGER qf, a, b; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&a);
    rfpf_status("Initialising DLSS");
    while (WaitForSingleObject(s_dlss_early_th, 15) == WAIT_TIMEOUT) {
        MSG msg; while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    }
    rfpf_status(NULL);
    QueryPerformanceCounter(&b);
    fprintf(stderr, "[DLSS] waited %.0f ms under the start-up panel for the early NGX init (RFOM_DLSS_PANEL_WAIT=%d)%c",
            (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)qf.QuadPart, m, 10);
}
static int dlss_early_mode(void)
{
    static int m = -1;
    if (m < 0) { const char* e = getenv("RFOM_DLSS_EARLY_INIT"); m = e ? atoi(e) : 1; if (m < 0 || m > 2) m = 1; }
    return m;
}
static void dlss_early_init_start(void)
{
    if (fsr_mode() != 2 || !dlss_early_mode() || s_dlss_early_th || s_dlss_dll || s_dlss_fail || !s_d3d.device) return;
    if (dlss_early_mode() == 2) { dlss_early_thread(NULL); return; }
    s_dlss_early_th = CreateThread(NULL, 1u << 20, dlss_early_thread, NULL, 0, NULL);
}
static int dlss_load(void)
{
    if (s_dlss_early_th) {
        if (WaitForSingleObject(s_dlss_early_th, 0) != WAIT_OBJECT_0) {
            LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
            WaitForSingleObject(s_dlss_early_th, INFINITE);
            QueryPerformanceCounter(&b);
            fprintf(stderr, "[DLSS] waited %.0f ms for the early NGX init%c",
                    (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart, 10);
        }
        CloseHandle(s_dlss_early_th); s_dlss_early_th = NULL;
    }
    return dlss_load_impl();
}
static int dlss_load_impl(void)
{
    if (s_dlss_fail) return 0;
    if (s_dlss_dll) return 1;
    wchar_t dir[MAX_PATH]; DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
    while (n && dir[n - 1] != L'\\' && dir[n - 1] != L'/') n--;
    dir[n ? n - 1 : 0] = 0;
    HMODULE m = LoadLibraryA("rfom_dlss.dll");
    if (m) {
        p_dlss_init    = (int (*)(ID3D12Device*, const wchar_t*, RfomDlssLog))(void*)GetProcAddress(m, "rfom_dlss_init");
        p_dlss_create  = (int (*)(ID3D12GraphicsCommandList*, unsigned, unsigned, unsigned, unsigned, int, unsigned))(void*)GetProcAddress(m, "rfom_dlss_create");
        p_dlss_eval    = (int (*)(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                                  float, float, float, float, int, float))(void*)GetProcAddress(m, "rfom_dlss_eval");
        p_dlss_eval2   = (int (*)(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                                  float, float, float, float, int, float, ID3D12Resource*))(void*)GetProcAddress(m, "rfom_dlss_eval2");
        p_dlss_release = (void (*)(void))(void*)GetProcAddress(m, "rfom_dlss_release");
        p_dlss_subrect = (int (*)(unsigned, unsigned))(void*)GetProcAddress(m, "rfom_dlss_subrect");
    }
    if (!m || !p_dlss_init || !p_dlss_create || !p_dlss_eval || !p_dlss_release) {
        fprintf(stderr, "[DLSS] rfom_dlss.dll not found next to the exe (or incomplete) -- using FSR 3.1%c", 10);
        s_dlss_fail = 1; return 0;
    }
    if (!p_dlss_init(s_d3d.device, dir, dlss_log)) {
        fprintf(stderr, "[DLSS] NGX unavailable (non-NVIDIA GPU, old driver or no nvngx_dlss.dll) -- using FSR 3.1%c", 10);
        s_dlss_fail = 1; return 0;
    }
    s_dlss_dll = m;
    fprintf(stderr, "[DLSS] NGX initialised%c", 10);
    return 1;
}

/* ---- Intel XeSS through libxess.dll (RSX_FSR=3) ---- */
static int s_xess_on, s_xess_need, s_xess_bad;
static u32 s_xess_rw, s_xess_rh;     /* render size the XeSS context was initialised for */
static int s_xess_q;                 /* its preset (RSX_DYN_RES keeps it while the size fits) */
#if RSX_HAVE_XESS
typedef xess_result_t (*PfnXessD3D12CreateContext)(ID3D12Device*, xess_context_handle_t*);
typedef xess_result_t (*PfnXessD3D12Init)(xess_context_handle_t, const xess_d3d12_init_params_t*);
typedef xess_result_t (*PfnXessD3D12Execute)(xess_context_handle_t, ID3D12GraphicsCommandList*, const xess_d3d12_execute_params_t*);
typedef xess_result_t (*PfnXessDestroyContext)(xess_context_handle_t);
typedef xess_result_t (*PfnXessGetOptimalInputResolution)(xess_context_handle_t, const xess_2d_t*, xess_quality_settings_t,
                                                         xess_2d_t*, xess_2d_t*, xess_2d_t*);
typedef xess_result_t (*PfnXessSetFloat2)(xess_context_handle_t, float, float);
typedef xess_result_t (*PfnXessSetFloat)(xess_context_handle_t, float);
typedef xess_result_t (*PfnXessGetVersion)(xess_version_t*);
typedef xess_result_t (*PfnXessSetLoggingCallback)(xess_context_handle_t, xess_logging_level_t, xess_app_log_callback_t);
typedef xess_result_t (*PfnXessCtx)(xess_context_handle_t);
static HMODULE s_xess_dll; static int s_xess_fail;
static xess_context_handle_t s_xess_ctx;
static PfnXessD3D12CreateContext p_xessD3D12CreateContext;
static PfnXessD3D12Init p_xessD3D12Init;
static PfnXessD3D12Execute p_xessD3D12Execute;
static PfnXessDestroyContext p_xessDestroyContext;
static PfnXessGetOptimalInputResolution p_xessGetOptimalInputResolution;
static PfnXessSetFloat2 p_xessSetVelocityScale, p_xessSetJitterScale;
static PfnXessSetFloat p_xessSetMaxResponsiveMaskValue;
static PfnXessGetVersion p_xessGetVersion;
static PfnXessSetLoggingCallback p_xessSetLoggingCallback;
static PfnXessCtx p_xessIsOptimalDriver;
static void xess_log(const char* m, xess_logging_level_t lv)
{
    static int n = 0; if (n++ > 60) return;
    fprintf(stderr, "[XeSS] %s: %s%c", lv >= XESS_LOGGING_LEVEL_ERROR ? "error" : "warning", m ? m : "", 10);
}
static int xess_load(void)
{
    if (s_xess_fail) return 0;
    if (s_xess_ctx) return 1;
    if (!s_xess_dll) {
        wchar_t p[MAX_PATH]; DWORD n = GetModuleFileNameW(NULL, p, MAX_PATH);
        while (n && p[n - 1] != L'\\' && p[n - 1] != L'/') n--;
        p[n] = 0;
        if (n + 12 < MAX_PATH) wcscat(p, L"libxess.dll");
        HMODULE m = LoadLibraryExW(p, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (m) {
#define XS_GET(v, T, name) v = (T)(void*)GetProcAddress(m, name)
            XS_GET(p_xessD3D12CreateContext, PfnXessD3D12CreateContext, "xessD3D12CreateContext");
            XS_GET(p_xessD3D12Init, PfnXessD3D12Init, "xessD3D12Init");
            XS_GET(p_xessD3D12Execute, PfnXessD3D12Execute, "xessD3D12Execute");
            XS_GET(p_xessDestroyContext, PfnXessDestroyContext, "xessDestroyContext");
            XS_GET(p_xessGetOptimalInputResolution, PfnXessGetOptimalInputResolution, "xessGetOptimalInputResolution");
            XS_GET(p_xessSetVelocityScale, PfnXessSetFloat2, "xessSetVelocityScale");
            XS_GET(p_xessSetJitterScale, PfnXessSetFloat2, "xessSetJitterScale");
            XS_GET(p_xessSetMaxResponsiveMaskValue, PfnXessSetFloat, "xessSetMaxResponsiveMaskValue");
            XS_GET(p_xessGetVersion, PfnXessGetVersion, "xessGetVersion");
            XS_GET(p_xessSetLoggingCallback, PfnXessSetLoggingCallback, "xessSetLoggingCallback");
            XS_GET(p_xessIsOptimalDriver, PfnXessCtx, "xessIsOptimalDriver");
#undef XS_GET
        }
        if (!m || !p_xessD3D12CreateContext || !p_xessD3D12Init || !p_xessD3D12Execute || !p_xessDestroyContext ||
            !p_xessGetOptimalInputResolution || !p_xessSetVelocityScale) {
            fprintf(stderr, "[XeSS] libxess.dll not found next to the exe (or incomplete) -- using FSR 3.1%c", 10);
            if (m) FreeLibrary(m);
            s_xess_fail = 1; return 0;
        }
        s_xess_dll = m;
        xess_version_t v; memset(&v, 0, sizeof v);
        if (p_xessGetVersion && p_xessGetVersion(&v) == XESS_RESULT_SUCCESS)
            fprintf(stderr, "[XeSS] libxess.dll %u.%u.%u%c", v.major, v.minor, v.patch, 10);
    }
    const xess_result_t r = p_xessD3D12CreateContext(s_d3d.device, &s_xess_ctx);
    if (r != XESS_RESULT_SUCCESS || !s_xess_ctx) {
        fprintf(stderr, "[XeSS] context creation failed (%d: GPU or driver unsupported) -- using FSR 3.1%c", (int)r, 10);
        s_xess_ctx = NULL; s_xess_fail = 1; return 0;
    }
    if (p_xessSetLoggingCallback) p_xessSetLoggingCallback(s_xess_ctx, XESS_LOGGING_LEVEL_WARNING, xess_log);
    if (p_xessIsOptimalDriver && p_xessIsOptimalDriver(s_xess_ctx) != XESS_RESULT_SUCCESS)
        fprintf(stderr, "[XeSS] note: the GPU driver is older than XeSS recommends%c", 10);
    return 1;
}
static const char* xess_qname(int q)
{
    switch (q) {
    case XESS_QUALITY_SETTING_AA: return "Native AA";
    case XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS: return "Ultra Quality Plus";
    case XESS_QUALITY_SETTING_ULTRA_QUALITY: return "Ultra Quality";
    case XESS_QUALITY_SETTING_QUALITY: return "Quality";
    case XESS_QUALITY_SETTING_BALANCED: return "Balanced";
    case XESS_QUALITY_SETTING_PERFORMANCE: return "Performance";
    case XESS_QUALITY_SETTING_ULTRA_PERFORMANCE: return "Ultra Performance";
    default: return "?";
    }
}
static int xess_forced(void)
{
    static int q = -1;
    if (q < 0) {
        const char* e = getenv("RSX_XESS_QUALITY"); q = 0;
        if (e && *e) {
            static const struct { const char* n; int v; } t[] = {
                {"aa", 106}, {"native", 106}, {"uqp", 105}, {"ultra_quality_plus", 105}, {"uq", 104}, {"ultra_quality", 104},
                {"q", 103}, {"quality", 103}, {"b", 102}, {"balanced", 102}, {"p", 101}, {"performance", 101},
                {"up", 100}, {"ultra_performance", 100} };
            for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (!_stricmp(e, t[i].n)) q = t[i].v;
            if (!q && atoi(e) >= 100 && atoi(e) <= 106) q = atoi(e);
            if (!q && _stricmp(e, "auto")) fprintf(stderr, "[XeSS] RSX_XESS_QUALITY=%s not recognised -- auto%c", e, 10);
        }
    }
    return q;
}
static int xess_fits(int q, u32 rw, u32 rh, u32 w, u32 h)
{
    xess_2d_t out = { w, h }, opt, mn, mx;
    if (p_xessGetOptimalInputResolution(s_xess_ctx, &out, (xess_quality_settings_t)q, &opt, &mn, &mx) != XESS_RESULT_SUCCESS) return 0;
    return rw >= mn.x && rh >= mn.y && rw <= mx.x && rh <= mx.y;
}
/* The preset for a rw x rh render corner of a w x h output: native -> AA; else the
 * preset made for this ratio or the next lower resolution whose range holds it. */
static int xess_pick(u32 rw, u32 rh, u32 w, u32 h)
{
    const int f = xess_forced();
    if (f && xess_fits(f, rw, rh, w, h)) return f;
    if (f) { static int warned = 0; if (!warned++) fprintf(stderr, "[XeSS] %s does not cover %ux%u -> %ux%u -- auto%c", xess_qname(f), rw, rh, w, h, 10); }
    if (rw >= w && rh >= h) return XESS_QUALITY_SETTING_AA;
    static const int order[6] = { XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS, XESS_QUALITY_SETTING_ULTRA_QUALITY, XESS_QUALITY_SETTING_QUALITY,
                                  XESS_QUALITY_SETTING_BALANCED, XESS_QUALITY_SETTING_PERFORMANCE, XESS_QUALITY_SETTING_ULTRA_PERFORMANCE };
    static const float ratio[6] = { 1.3f, 1.5f, 1.7f, 2.0f, 2.3f, 3.0f };
    const float r = (float)w / (float)(rw ? rw : 1);
    for (int i = 0; i < 6; i++) if (ratio[i] >= r - 0.02f && xess_fits(order[i], rw, rh, w, h)) return order[i];
    for (int i = 5; i >= 0; i--) if (xess_fits(order[i], rw, rh, w, h)) return order[i];
    return 0;
}
/* (Re)initialise for rw x rh -> w x h. Called with the GPU idle on the old context. */
static int xess_init(u32 rw, u32 rh, u32 w, u32 h)
{
    const int q = xess_pick(rw, rh, w, h);
    if (!q) { fprintf(stderr, "[XeSS] no preset covers %ux%u -> %ux%u%c", rw, rh, w, h, 10); return 0; }
    xess_d3d12_init_params_t ip; memset(&ip, 0, sizeof ip);
    ip.outputResolution.x = w; ip.outputResolution.y = h;
    ip.qualitySetting = (xess_quality_settings_t)q;
    ip.initFlags = XESS_INIT_FLAG_LDR_INPUT_COLOR;
    { const char* e = getenv("RSX_FSR_LINEAR"); if (e && atoi(e)) ip.initFlags = XESS_INIT_FLAG_NONE; }
    if (fsr_rx_val() > 0.0f) ip.initFlags |= XESS_INIT_FLAG_RESPONSIVE_PIXEL_MASK;
    const xess_result_t r = p_xessD3D12Init(s_xess_ctx, &ip);
    if (r != XESS_RESULT_SUCCESS) { fprintf(stderr, "[XeSS] init failed (%d)%c", (int)r, 10); return 0; }
    /* motion vectors are in UV units of the render corner (previous - current), like FSR's */
    p_xessSetVelocityScale(s_xess_ctx, (float)rw, (float)rh);
    if (p_xessSetJitterScale) {
        static float js = 0.0f; if (js == 0.0f) { const char* e = getenv("RSX_XESS_JITTER_SIGN"); js = (e && atoi(e) < 0) ? -1.0f : 1.0f; }
        p_xessSetJitterScale(s_xess_ctx, js, js);
    }
    if (p_xessSetMaxResponsiveMaskValue) p_xessSetMaxResponsiveMaskValue(s_xess_ctx, 1.0f);
    s_xess_rw = rw; s_xess_rh = rh; s_xess_q = q;
    fprintf(stderr, "[XeSS] %s at %ux%u -> %ux%u%c", xess_qname(q), rw, rh, w, h, 10);
    return 1;
}
static void xess_release(void)
{
    if (s_xess_ctx) { p_xessDestroyContext(s_xess_ctx); s_xess_ctx = NULL; }
}
#else
static int xess_load(void)
{
    static int once = 0; if (!once++) fprintf(stderr, "[XeSS] not built in (no XeSS SDK headers) -- using FSR 3.1%c", 10);
    return 0;
}
static void xess_release(void) {}
#endif
static int fsr_live(void) { return s_fsr_ctx != NULL || s_dlss_on || s_xess_on; }
/* RSX_FSR_GPUTIME=1 (default 0): GPU timestamps around the motion-vector replay
 * pass(es) and the upscaler dispatch, averaged into the "[FSR] stats/600" line.
 * Results are read FSR_GT_FR frames later from a persistently mapped readback
 * buffer: no fence wait, no Map/Unmap per frame (a not-yet-finished frame just
 * reads as a stale sample and is discarded). */
#define FSR_GT_FR 8u
#define FSR_GT_Q  32u   /* timestamps per frame (16 begin/end pairs) */
static ID3D12QueryHeap* s_gt_qh; static ID3D12Resource* s_gt_rb; static const u64* s_gt_map;
static u32 s_gt_n[FSR_GT_FR]; static u8 s_gt_kind[FSR_GT_FR][FSR_GT_Q / 2];
static u32 s_gt_frame[FSR_GT_FR];   /* render frame that owns the ring entry (0 = none) */
static double s_gt_ms[2]; static u32 s_gt_frames; static double s_gt_tick_ms;
static int fsr_gt_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RSX_FSR_GPUTIME"); on = e ? atoi(e) : 0; }
    if (on <= 0) return 0;
    if (s_gt_map) return 1;
    D3D12_QUERY_HEAP_DESC qd = {0}; qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = FSR_GT_FR * FSR_GT_Q;
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd = {0}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = (u64)FSR_GT_FR * FSR_GT_Q * 8u;
    rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    UINT64 freq = 0; void* m = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateQueryHeap(s_d3d.device, &qd, &IID_ID3D12QueryHeap, (void**)&s_gt_qh)) ||
        FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&s_gt_rb)) ||
        FAILED(s_d3d.cmd_queue->lpVtbl->GetTimestampFrequency(s_d3d.cmd_queue, &freq)) || !freq ||
        FAILED(s_gt_rb->lpVtbl->Map(s_gt_rb, 0, NULL, &m)) || !m) {
        fprintf(stderr, "[FSR] GPU timing unavailable%c", 10); on = 0; return 0;
    }
    s_gt_tick_ms = 1000.0 / (double)freq; s_gt_map = (const u64*)m;
    fprintf(stderr, "[FSR] GPU timing on (motion pass, upscaler)%c", 10);
    return 1;
}
/* kind 0 = motion-vector pass, 1 = upscaler. Returns the begin query, or -1. */
static int s_fsr_gpt_prev = -1;   /* RFOM_GPU_TIMING category the pass interrupted */
static int fsr_gt_begin(int kind)
{
    if (gpt_on()) { s_fsr_gpt_prev = gpt_get(); gpt_mark(kind ? GPT_UPSCALE : GPT_MOTION); }
    if (!fsr_gt_on()) return -1;
    const u32 fi = s_fsr_frame_r % FSR_GT_FR;
    if (s_gt_frame[fi] != s_fsr_frame_r) {   /* entry from FSR_GT_FR frames ago: harvest, then reuse */
        if (s_gt_frame[fi] && s_gt_n[fi]) {
            double ms[2] = {0, 0}; int ok = 1;
            for (u32 p = 0; p < s_gt_n[fi] / 2u; p++) {
                const u64 a = s_gt_map[fi * FSR_GT_Q + p * 2u], b = s_gt_map[fi * FSR_GT_Q + p * 2u + 1u];
                if (b <= a || (double)(b - a) * s_gt_tick_ms > 100.0) { ok = 0; break; }
                ms[s_gt_kind[fi][p] & 1u] += (double)(b - a) * s_gt_tick_ms;
            }
            if (ok) { s_gt_ms[0] += ms[0]; s_gt_ms[1] += ms[1]; s_gt_frames++; }
        }
        s_gt_frame[fi] = s_fsr_frame_r; s_gt_n[fi] = 0;
    }
    if (s_gt_n[fi] + 2u > FSR_GT_Q) return -1;
    const u32 q = fi * FSR_GT_Q + s_gt_n[fi];
    s_gt_kind[fi][s_gt_n[fi] / 2u] = (u8)kind; s_gt_n[fi] += 2u;
    s_d3d.cmd_list->lpVtbl->EndQuery(s_d3d.cmd_list, s_gt_qh, D3D12_QUERY_TYPE_TIMESTAMP, q);
    return (int)q;
}
static void fsr_gt_end(int q)
{
    if (gpt_on() && s_fsr_gpt_prev >= 0) { gpt_mark((s_fsr_gpt_prev == GPT_SCENE && gpt_get() == GPT_UPSCALE) ? GPT_BACKBUF : s_fsr_gpt_prev); s_fsr_gpt_prev = -1; }
    if (q < 0) return;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    cl->lpVtbl->EndQuery(cl, s_gt_qh, D3D12_QUERY_TYPE_TIMESTAMP, (UINT)q + 1u);
    cl->lpVtbl->ResolveQueryData(cl, s_gt_qh, D3D12_QUERY_TYPE_TIMESTAMP, (UINT)q, 2, s_gt_rb, (u64)q * 8u);
}
static void fsr_msg(uint32_t type, const wchar_t* msg)
{
    static int n = 0; if (n++ > 60) return;
    char buf[512]; int k = 0;
    for (; msg && msg[k] && k < 510; k++) buf[k] = (char)(msg[k] < 128 ? msg[k] : '?');
    buf[k] = 0;
    fprintf(stderr, "[FSR] %s: %s%c", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", buf, 10);
}

static ID3D12Resource* fsr_tex(u32 w, u32 h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st, const float* clear)
{
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {0};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = w; td.Height = h; td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = f; td.SampleDesc.Count = 1; td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN; td.Flags = fl;
    D3D12_CLEAR_VALUE cv; memset(&cv, 0, sizeof cv); cv.Format = f;
    if (clear) memcpy(cv.Color, clear, 16);
    ID3D12Resource* r = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td, st,
            (fl & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) ? &cv : NULL, &IID_ID3D12Resource, (void**)&r))) return NULL;
    return r;
}
static void fsr_barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES* cur, D3D12_RESOURCE_STATES to)
{
    if (!r || *cur == to) return;
    D3D12_RESOURCE_BARRIER b = {0};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r; b.Transition.StateBefore = *cur; b.Transition.StateAfter = to;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    *cur = to;
}
static D3D12_CPU_DESCRIPTOR_HANDLE fsr_rtv(int i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h; s_fsr_rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_fsr_rtv_heap, &h);
    h.ptr += (u64)i * s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return h;
}
/* PORT_DLSS_AUTO_ARCH (default 1; old name PORT_DLSS_AUTO_K): RSX_DLSS_PRESET unset / auto picks by GPU
 * architecture -- E (CNN) on RTX 20/30, where the transformer costs several times more; NVIDIA's default
 * (0: K / M / L by quality mode) on RTX 40/50 and unknown GPUs. =0: the old auto (always 0). */
static int dlss_auto_preset(void)
{
    if (!pdq_auto_arch_enabled(1)) return 0;
    const int arch = pdq_nv_arch(s_gpu_vendor, s_gpu_device);
    const int p = pdq_auto_preset(arch);
    if (p > 0) fprintf(stderr, "[DLSS] auto preset %c (%s, device %04X; RSX_DLSS_PRESET=default for NVIDIA's choice, PORT_DLSS_AUTO_ARCH=0 for the old auto)%c",
                       pdq_preset_letter((unsigned)p), pdq_arch_name(arch), s_gpu_device, 10);
    else if (p == 0) fprintf(stderr, "[DLSS] auto preset: NVIDIA default, K / M / L by quality mode (%s, device %04X)%c", pdq_arch_name(arch), s_gpu_device, 10);
    else fprintf(stderr, "[DLSS] auto preset: NVIDIA default (GPU %04X:%04X not classified)%c", s_gpu_vendor, s_gpu_device, 10);
    return p > 0 ? p : 0;
}
/* RSX_DLSS_PRESET -> NVSDK_NGX_DLSS_Hint_Render_Preset; unsupported values fall back to auto. */
static int dlss_preset_env(void)
{
    const char* e = getenv("RSX_DLSS_PRESET");
    if (!e) return dlss_auto_preset();
    { const char* raw = getenv("RSX_DLSS_PRESET_RAW");   /* =1: old behaviour, the number passed through unchecked */
      if (raw && *raw == '1') { const int n = atoi(e); return n < 0 ? 0 : n; } }
    while (*e == ' ') e++;
    if (!*e || !_stricmp(e, "auto")) return dlss_auto_preset();
    if (!_stricmp(e, "default") || !_stricmp(e, "nvidia")) return 0;
    int v = -1;
    if (((*e | 0x20) >= 'a' && (*e | 0x20) <= 'z') && (!e[1] || e[1] == ' ')) v = (*e | 0x20) - 'a' + 1;   /* A = 1 ... */
    else { char* end = NULL; long n = strtol(e, &end, 10); if (end != e && (!*end || *end == ' ')) v = (int)n; }
    switch (v) {
    case 0: case 5: case 6: case 10: case 11: case 12: case 13:
        if (v) fprintf(stderr, "[DLSS] preset %c (%d)%s%c", 'A' + v - 1, v, v < 10 ? " -- CNN model" : " -- transformer model", 10);
        return v;
    default:
        fprintf(stderr, "[DLSS] RSX_DLSS_PRESET=%s is not a preset this DLSS accepts (E F J K L M) -- using Auto%c", e, 10);
        return dlss_auto_preset();
    }
}

static void fsr_release(void)
{
    if (s_fsr_ctx && p_ffxDestroyContext) { wait_for_gpu(); p_ffxDestroyContext(&s_fsr_ctx, NULL); }
    s_fsr_ctx = NULL;
    if (s_dlss_on) { wait_for_gpu(); p_dlss_release(); s_dlss_on = 0; s_dlss_pre_ok = 0; }
    s_dlss_rw = s_dlss_rh = 0;
    if (s_xess_on) { wait_for_gpu(); s_xess_on = 0; }   /* the context is kept; re-initialised on the next dispatch */
    s_xess_rw = s_xess_rh = 0;
    if (s_fsr_mv)  { grave_defer(s_fsr_mv);  s_fsr_mv = NULL; }
    if (s_fsr_z)   { grave_defer(s_fsr_z);   s_fsr_z = NULL; }
    if (s_fsr_rx)  { grave_defer(s_fsr_rx);  s_fsr_rx = NULL; }
    if (s_fsr_out) { grave_defer(s_fsr_out); s_fsr_out = NULL; }
    if (s_fsr_vmk) { grave_defer(s_fsr_vmk); s_fsr_vmk = NULL; }
    s_fsr_vmk_w = s_fsr_vmk_h = s_fsr_vmk_fr = 0;
    s_fsr_cw = s_fsr_ch = 0;
}
/* Context + targets for a w x h scene (render = display: native AA). */
static int fsr_ensure(u32 w, u32 h, DXGI_FORMAT colour_fmt)
{
    if (!fsr_mode()) return 0;
    if (fsr_live() && s_fsr_cw == w && s_fsr_ch == h) return 1;
    const int use_dlss = fsr_mode() == 2 && !s_dlss_bad && dlss_load();
    if (!use_dlss && s_dlss_pre_ok && p_dlss_release) { p_dlss_release(); s_dlss_pre_ok = 0; }   /* its GPU work finished on the early thread */
    const int use_xess = !use_dlss && fsr_mode() == 3 && !s_xess_bad && xess_load();
    if (!use_dlss && !use_xess && (s_ffx_dll_fail || s_fsr_ctx_fail)) return 0;
    if (!use_dlss && !use_xess && !s_ffx_dll) {
        s_ffx_dll = LoadLibraryA("amd_fidelityfx_loader_dx12.dll");
        if (s_ffx_dll) {
            p_ffxCreateContext  = (PfnFfxCreateContext)(void*)GetProcAddress(s_ffx_dll, "ffxCreateContext");
            p_ffxDestroyContext = (PfnFfxDestroyContext)(void*)GetProcAddress(s_ffx_dll, "ffxDestroyContext");
            p_ffxDispatch       = (PfnFfxDispatch)(void*)GetProcAddress(s_ffx_dll, "ffxDispatch");
            p_ffxQuery          = (PfnFfxQuery)(void*)GetProcAddress(s_ffx_dll, "ffxQuery");
        }
        if (!s_ffx_dll || !p_ffxCreateContext || !p_ffxDispatch || !p_ffxDestroyContext) {
            s_ffx_dll_fail = 1;
            fprintf(stderr, "[FSR] amd_fidelityfx_loader_dx12.dll not found next to the exe (or incomplete) -- FSR off%c", 10);
            return 0;
        }
    }
    fsr_release();
    if (use_dlss) {
        s_dlss_on = 1; s_dlss_need = 1;   /* feature is created on the next dispatch's command list */
    } else if (use_xess) {
        s_xess_on = 1; s_xess_need = 1;   /* initialised for the render size on the next dispatch */
    } else {
    struct ffxCreateBackendDX12Desc be; memset(&be, 0, sizeof be);
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12; be.device = s_d3d.device;
    struct ffxCreateContextDescUpscale cd; memset(&cd, 0, sizeof cd);
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    cd.header.pNext = &be.header;
    cd.maxRenderSize.width = w; cd.maxRenderSize.height = h;
    cd.maxUpscaleSize.width = w; cd.maxUpscaleSize.height = h;
    /* RSX_FSR_AUTOEXP (default 0): the colour is 8-bit LDR, so FSR gets exposure 1
     * (preExposure 1, no exposure resource: FSR's default exposure texture reads 0,
     * which its shaders treat as 1), as DLSS (InPreExposure 1) and the R2/R3 FSR
     * paths do. Auto-exposure re-weighted the history as a bright sky changed
     * frame to frame (FSR-only sky ghosting). 1 = the old auto-exposure.
     * Home mode 1 flips it for an A/B. Debug checking only with RSX_FSR_DEBUG=1. */
    { static int ae = -1;
      if (ae < 0) { const char* e = getenv("RSX_FSR_AUTOEXP"); ae = (e && atoi(e) > 0) ? 1 : 0; }
      cd.flags = (ae != (s_fsr_ab == 1)) ? FFX_UPSCALE_ENABLE_AUTO_EXPOSURE : 0u; }
    s_fsr_ab_ctx = s_fsr_ab == 1;
    { const char* e = getenv("RSX_FSR_LINEAR"); if (!(e && atoi(e))) cd.flags |= FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE; }
    { const char* e = getenv("RSX_FSR_DEBUG"); if (e && atoi(e)) cd.flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING; }
    if (dynres_on()) cd.flags |= FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    cd.fpMessage = fsr_msg;
    ffxReturnCode_t rc = p_ffxCreateContext(&s_fsr_ctx, &cd.header, NULL);
    if (rc != FFX_API_RETURN_OK || !s_fsr_ctx) {
        s_fsr_ctx = NULL; s_fsr_ctx_fail = 1;
        fprintf(stderr, "[FSR] context creation failed (%u) -- FSR off%c", (unsigned)rc, 10);
        return 0;
    }
    if (p_ffxQuery) {
        struct ffxQueryGetProviderVersion pv; memset(&pv, 0, sizeof pv);
        pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        if (p_ffxQuery(&s_fsr_ctx, &pv.header) == FFX_API_RETURN_OK && pv.versionName)
            fprintf(stderr, "[FSR] upscaler provider: %s%c", pv.versionName, 10);
    }
    }
    if (!s_fsr_rtv_heap) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {0}; hd.NumDescriptors = 3; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        s_d3d.device->lpVtbl->CreateDescriptorHeap(s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_fsr_rtv_heap);
    }
    static const float zero4[4] = {0, 0, 0, 0}, one4[4] = {1, 1, 1, 1};
    s_fsr_mv  = fsr_tex(w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET, zero4);
    s_fsr_z   = fsr_tex(w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET, one4);
    s_fsr_rx  = fsr_tex(w, h, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, zero4);
    s_fsr_rx_st = D3D12_RESOURCE_STATE_RENDER_TARGET;
    s_fsr_out = fsr_tex(w, h, colour_fmt, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL);
    s_fsr_mv_st = s_fsr_z_st = D3D12_RESOURCE_STATE_RENDER_TARGET; s_fsr_out_st = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (!s_fsr_rtv_heap || !s_fsr_mv || !s_fsr_z || !s_fsr_rx || !s_fsr_out) {
        fprintf(stderr, "[FSR] target allocation failed -- FSR off%c", 10);
        fsr_release(); s_fsr_ctx_fail = 1; s_dlss_bad = 1; s_xess_bad = 1; return 0;
    }
    s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_fsr_mv, NULL, fsr_rtv(0));
    s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_fsr_z, NULL, fsr_rtv(1));
    s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_fsr_rx, NULL, fsr_rtv(2));
    s_fsr_cw = w; s_fsr_ch = h;
    s_fsr_last_frame = 0;
    fprintf(stderr, "[FSR] native AA at %ux%u%s%c", w, h, s_dlss_on ? " (NVIDIA DLAA)" : s_xess_on ? " (Intel XeSS)" : "", 10);
    return 1;
}

/* ---- motion-vector pass: shaders + pipelines ---- */
static const char s_mv_ps_hlsl[] =
"struct MVOut { float4 pos:SV_Position; float4 cur:TEXCOORD0; float4 prv:TEXCOORD1; };\n"
"struct MVT { float2 mv:SV_Target0; float z:SV_Target1; float rx:SV_Target2; };\n"
"cbuffer MVK : register(b4) { float4 mv_k; };\n"   /* w -1: unmatched (-1 - depth), -2: ambiguous match (-3 - depth) for the fill; negative keeps the precision */
"#ifndef RXV\n#define RXV 0.0\n#endif\n"
"#ifdef MVCUT\n"   /* cut-out draws: the scene's depth (D24 in the low bits, a copy) and its row pitch in texels */
"ByteAddressBuffer mvc_z : register(t31);\n"
"cbuffer MVC : register(b5) { uint mvc_pitch; float mvc_tol; };\n"
"#endif\n"
"MVT main(MVOut i) {\n"
"#ifdef MVCUT\n"   /* a hole of the card: the scene there is behind the card's own depth -- not this draw's pixel */
"    { const float s = max(abs(ddx(i.pos.z)), abs(ddy(i.pos.z)));\n"
"      const uint2 q = uint2(i.pos.xy);\n"
"      const float sz = (float)(mvc_z.Load((q.y * mvc_pitch + q.x) * 4u) & 0xFFFFFFu) * (1.0 / 16777215.0);\n"
"      if (sz - i.pos.z > mvc_tol + 4.0 * s) discard; }\n"
"#endif\n"
"    MVT o; o.rx = RXV; o.z = i.prv.z > 1e29 ? i.cur.z : i.prv.z < -0.5 ? (mv_k.w < -1.5 ? -3.0 : -1.0) - saturate(i.pos.z) : i.pos.z;\n"
"    if (abs(i.prv.w) < 1e-6 || abs(i.cur.w) < 1e-6) { o.mv = float2(0, 0); return o; }\n"
"    float2 c = i.cur.xy / i.cur.w, p = i.prv.xy / i.prv.w;\n"
"    o.mv = (p - c) * float2(0.5, -0.5);\n"   /* UV units, previous minus current */
"    return o;\n"
"}\n";

static int mv_init(void)
{
    if (s_mv_rs && s_mv_ps) return 1;
    if (s_mv_init_fail) return 0;
    D3D12_ROOT_PARAMETER rp[6]; memset(rp, 0, sizeof rp);
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[0].Descriptor.ShaderRegister = 0; rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[1].Descriptor.ShaderRegister = 3; rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; rp[2].Descriptor.ShaderRegister = 30; rp[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[3].Constants.ShaderRegister = 4;
    rp[3].Constants.Num32BitValues = 4; rp[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;   /* the PS reads mv_k.w too */
    rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[4].Constants.ShaderRegister = 5;   /* cut-out PS: pitch, tolerance */
    rp[4].Constants.Num32BitValues = 2; rp[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    rp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; rp[5].Descriptor.ShaderRegister = 31; rp[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd = {0};
    rd.NumParameters = 6; rd.pParameters = rp;
    rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob *sig = NULL, *err = NULL;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) {
        if (err) err->lpVtbl->Release(err); s_mv_init_fail = 1; return 0; }
    HRESULT hr = s_d3d.device->lpVtbl->CreateRootSignature(s_d3d.device, 0, sig->lpVtbl->GetBufferPointer(sig),
        sig->lpVtbl->GetBufferSize(sig), &IID_ID3D12RootSignature, (void**)&s_mv_rs);
    sig->lpVtbl->Release(sig);
    if (FAILED(hr)) { s_mv_init_fail = 1; return 0; }
    if (FAILED(shc_compile(s_mv_ps_hlsl, sizeof s_mv_ps_hlsl - 1, "fsr_mv_ps", "main", "ps_5_0", &s_mv_ps, &err)) || !s_mv_ps) {
        fprintf(stderr, "[FSR] MV pixel shader: %s%c", err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?", 10);
        if (err) err->lpVtbl->Release(err);
        s_mv_init_fail = 1; return 0;
    }
    if (err) err->lpVtbl->Release(err); err = NULL;
    { char tx[sizeof s_mv_ps_hlsl + 64];   /* v189: same shader, reactive value baked in */
      const int k = snprintf(tx, sizeof tx, "#define RXV %.4f\n%s", fsr_rx_val(), s_mv_ps_hlsl);
      if (FAILED(shc_compile(tx, (size_t)k, "fsr_rx_ps", "main", "ps_5_0", &s_rx_ps, &err))) s_rx_ps = NULL;
      if (err) err->lpVtbl->Release(err); err = NULL; }
    { char tx[sizeof s_mv_ps_hlsl + 64];   /* cut-out draws: same shader, holes discarded */
      const int k = snprintf(tx, sizeof tx, "#define MVCUT 1\n%s", s_mv_ps_hlsl);
      if (FAILED(shc_compile(tx, (size_t)k, "fsr_mvc_ps", "main", "ps_5_0", &s_mvc_ps, &err)) || !s_mvc_ps) {
          fprintf(stderr, "[FSR] MV cut-out shader: %s -- cut-out draws keep the full card%c", err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?", 10);
          s_mvc_ps = NULL; }
      if (err) err->lpVtbl->Release(err); }
    return 1;
}

/* PORT_MBLUR weapon mask PS: 1 where a view-attached draw passes the scene's depth test */
static int vmk_ps_init(void)
{
    if (s_vmk_ps) return 1;
    if (s_vmk_fail) return 0;
    static const char src[] =
        "struct MVOut { float4 pos:SV_Position; float4 cur:TEXCOORD0; float4 prv:TEXCOORD1; };\n"
        "float main(MVOut i) : SV_Target0 { return 1.0; }\n";
    ID3DBlob* err = NULL;
    if (FAILED(shc_compile(src, sizeof src - 1, "fsr_vmk_ps", "main", "ps_5_0", &s_vmk_ps, &err)) || !s_vmk_ps) {
        fprintf(stderr, "[FSR] motion blur weapon mask shader: %s -- mask off%c", err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?", 10);
        s_vmk_ps = NULL; s_vmk_fail = 1;
    }
    if (err) err->lpVtbl->Release(err);
    return s_vmk_ps != NULL;
}

/* Text substitution into a new buffer. */
static char* mv_subst(const char* s, size_t n, const char* const* from, const char* const* to, int k)
{
    size_t cap = n * 2 + 1024, o = 0;
    char* out = (char*)malloc(cap); if (!out) return NULL;
    for (size_t i = 0; i < n; ) {
        int hit = -1;
        for (int q = 0; q < k; q++) { size_t L = strlen(from[q]); if (i + L <= n && !memcmp(s + i, from[q], L)) { hit = q; break; } }
        if (o + 64 + (hit >= 0 ? strlen(to[hit]) : 1) >= cap) { cap *= 2; char* t = (char*)realloc(out, cap); if (!t) { free(out); return NULL; } out = t; }
        if (hit >= 0) { size_t L = strlen(to[hit]); memcpy(out + o, to[hit], L); o += L; i += strlen(from[hit]); }
        else out[o++] = s[i++];
    }
    out[o] = 0;
    return out;
}
/* RSX_FSR_MV_PRUNE (default 1; 0 = the old text): the motion VS uses only the
 * position of each of its two inlined copies of the game's VS, but FXC still
 * chewed through the whole program twice (1-15 s per program on a 6-core while
 * playing). Drop the statements whose result never reaches o[0] before the text
 * is built: a backward liveness pass over the translator's straight-line form
 * ({ float4 _v = ...; r[N].m = _v.m; } blocks, a0/a1 loads, v[N] fetches).
 * Anything else (flow control, dynamic register indexing, an unknown line)
 * keeps the full text. It removes only code FXC removes anyway: all 383 such
 * programs of a full local cache compiled to identical assembly, 37% less FXC
 * time. The worker first looks the unpruned text up in the cache, so programs
 * cached earlier (or seeded by shaderscan) are not compiled again. */
static int mv_prune_on(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RSX_FSR_MV_PRUNE"); v = (e && e[0] == '0') ? 0 : 1; }
    return v;
}
#define MVP_REGS 64
typedef struct { const char* p; size_t n; u8 isv, ndef; u8 dk[8], di[8], dm[8], dc[8]; u64 use[5]; } MvpStmt;
static int mvp_ident(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static int mvp_lit(const char* s, const char* e, const char* lit)
{
    const size_t L = strlen(lit);
    return (size_t)(e - s) >= L && !memcmp(s, lit, L);
}
/* register reads in [s, e): r o v cc (constant index) and a0/a1. 0 = not modelled. */
static int mvp_uses(const char* s, const char* e, u64 use[5])
{
    static const char* const pre[4] = { "cc[", "r[", "o[", "v[" };
    static const int kind[4] = { 3, 0, 1, 2 };
    for (const char* p = s; p < e; p++) {
        if (p > s && mvp_ident(p[-1])) continue;
        if (*p == 'a' && p + 1 < e && (p[1] == '0' || p[1] == '1') && (p + 2 >= e || !mvp_ident(p[2]))) {
            use[4] |= 1ull << (p[1] - '0'); p++; continue;
        }
        for (int k = 0; k < 4; k++) {
            if (!mvp_lit(p, e, pre[k])) continue;
            const char* q = p + strlen(pre[k]);
            int idx = 0, nd = 0;
            while (q < e && *q >= '0' && *q <= '9' && nd < 3) { idx = idx * 10 + (*q - '0'); q++; nd++; }
            if (!nd || q >= e || *q != ']' || idx >= MVP_REGS) return 0;
            use[kind[k]] |= 1ull << idx;
            p = q;
            break;
        }
    }
    return 1;
}
static int mvp_mask(const char** pp, const char* e, u8* m)
{
    const char* p = *pp; *m = 0;
    while (p < e && (*p == 'x' || *p == 'y' || *p == 'z' || *p == 'w')) {
        *m |= (u8)(*p == 'x' ? 1 : *p == 'y' ? 2 : *p == 'z' ? 4 : 8); p++; }
    if (p == *pp || p - *pp > 4) return 0;
    *pp = p; return 1;
}
/* "[if (COND) ](r|o|cc)[N].MASK = _v.MASK;" */
static int mvp_def(const char* s, const char* e, MvpStmt* st)
{
    u8 cond = 0;
    if (mvp_lit(s, e, "if (")) {
        const char* q = NULL;
        for (const char* p = s; p + 1 < e; p++) if (p[0] == ')' && p[1] == ' ') q = p;
        if (!q) return 0;
        if (!mvp_uses(s + 4, q, st->use)) return 0;
        s = q + 2; cond = 1;
    }
    int k;
    if (mvp_lit(s, e, "cc[")) { k = 3; s += 3; } else if (mvp_lit(s, e, "r[")) { k = 0; s += 2; }
    else if (mvp_lit(s, e, "o[")) { k = 1; s += 2; } else return 0;
    int idx = 0, nd = 0;
    while (s < e && *s >= '0' && *s <= '9' && nd < 3) { idx = idx * 10 + (*s - '0'); s++; nd++; }
    if (!nd || idx >= MVP_REGS || !mvp_lit(s, e, "].")) return 0;
    s += 2;
    u8 m, m2;
    if (!mvp_mask(&s, e, &m) || !mvp_lit(s, e, " = _v.")) return 0;
    s += 6;
    if (!mvp_mask(&s, e, &m2) || e - s != 1 || *s != ';' || st->ndef >= 8) return 0;
    st->dk[st->ndef] = (u8)k; st->di[st->ndef] = (u8)idx; st->dm[st->ndef] = m; st->dc[st->ndef] = cond; st->ndef++;
    return 1;
}
/* m: "VSOutput main(...) {" through the end of the text. malloc'd pruned
 * function, NULL = keep the original (not the modelled form, or nothing to drop). */
static char* mv_prune_main(const char* m)
{
    const size_t fn = strlen(m);
    size_t nl = 1;
    for (size_t i = 0; i < fn; i++) nl += m[i] == '\n';
    const char** ls = (const char**)malloc(nl * sizeof *ls);
    size_t* ln = (size_t*)malloc(nl * sizeof *ln);
    MvpStmt* st = (MvpStmt*)calloc(nl * 4 + 16, sizeof *st);   /* a v[] line holds up to 4 fetches */
    u8* keep = (u8*)calloc(nl * 4 + 16, 1);
    u8* head = (u8*)calloc(nl, 1);
    char* out = NULL;
    size_t L = 0, ns = 0, endi = 0;
    int ok = ls && ln && st && keep && head, only_v = 1;
    if (ok) {
        const char* p = m;
        for (size_t i = 0; i < nl; i++) {
            const char* q = strchr(p, '\n');
            ls[L] = p; ln[L] = q ? (size_t)(q - p) : strlen(p); L++;
            if (!q) break;
            p = q + 1;
        }
        ok = 0;
        for (size_t i = 1; i + 2 < L; i++) {
            const char* t = ls[i]; const char* e = t + ln[i];
            while (t < e && *t == ' ') t++;
            if (e - t == 13 && !memcmp(t, "VSOutput Out;", 13)) { endi = i; ok = 1; break; }
        }
    }
    if (ok) {   /* the position must come from o[0] alone */
        const char* t = ls[endi + 1]; const char* e = t + ln[endi + 1];
        while (t < e && *t == ' ') t++;
        const char* t2 = ls[endi + 2]; const char* e2 = t2 + ln[endi + 2];
        while (t2 < e2 && *t2 == ' ') t2++;
        ok = e - t == 17 && !memcmp(t, "float4 _p = o[0];", 17) &&
             mvp_lit(t2, e2, "Out.pos = float4(_p.xyz * vp_posscale.xyz + _p.w * vp_posoffset.xyz, _p.w);");
    }
    static const char* const hp[] = { "float4 v[", "float4 r[", "[unroll] for (int _i", "[unroll] for (int _j",
                                       "int4 a0 = (int4)0;", "float4 cc[2];" };
    for (size_t i = 1; ok && i < endi; i++) {
        const char* t = ls[i]; const char* e = t + ln[i];
        while (t < e && *t == ' ') t++;
        while (e > t && (e[-1] == ' ' || e[-1] == '\r')) e--;
        if (t == e) continue;
        if (mvp_lit(t, e, "{ float4 _v =")) {
            MvpStmt* s = &st[ns];
            s->p = ls[i];
            if (memchr(t, '}', (size_t)(e - t)) || !mvp_uses(t, e, s->use)) { ok = 0; break; }
            size_t j = i + 1;
            for (; j < endi; j++) {
                const char* a = ls[j]; const char* b = a + ln[j];
                while (a < b && *a == ' ') a++;
                while (b > a && (b[-1] == ' ' || b[-1] == '\r')) b--;
                if (b - a == 1 && *a == '}') break;
                if (!mvp_def(a, b, s)) { ok = 0; break; }
            }
            if (!ok || j >= endi) { ok = 0; break; }
            s->n = (size_t)(ls[j] + ln[j] - s->p);
            ns++; only_v = 0; i = j;
            continue;
        }
        if (mvp_lit(t, e, "{ int4 _a = ")) {   /* "{ int4 _a = EXPR; aN.MASK = _a.MASK; }" */
            const char* q = NULL;
            for (const char* p = t; p + 4 < e; p++) if (p[0] == ';' && p[1] == ' ' && p[2] == 'a' && (p[3] == '0' || p[3] == '1') && p[4] == '.') q = p;
            MvpStmt* s = &st[ns];
            u8 m1, m2;
            const char* r = q ? q + 5 : NULL;
            if (!q || !mvp_uses(t + 12, q, s->use) || !mvp_mask(&r, e, &m1) || !mvp_lit(r, e, " = _a.")) { ok = 0; break; }
            r += 6;
            if (!mvp_mask(&r, e, &m2) || e - r != 3 || memcmp(r, "; }", 3)) { ok = 0; break; }
            s->p = ls[i]; s->n = ln[i];
            s->dk[0] = 4; s->di[0] = (u8)(q[3] - '0'); s->dm[0] = m1; s->ndef = 1;
            ns++; only_v = 0;
            continue;
        }
        if (mvp_lit(t, e, "v[")) {   /* "v[N]=EXPR;  v[N]=EXPR; ..." */
            const char* p = t;
            while (ok && p < e) {
                while (p < e && *p == ' ') p++;
                if (p >= e) break;
                const char* sc = (const char*)memchr(p, ';', (size_t)(e - p));
                if (!sc || !mvp_lit(p, sc, "v[")) { ok = 0; break; }
                const char* q = p + 2;
                int idx = 0, nd = 0;
                while (q < sc && *q >= '0' && *q <= '9' && nd < 3) { idx = idx * 10 + (*q - '0'); q++; nd++; }
                if (!nd || idx >= MVP_REGS || !mvp_lit(q, sc, "]=")) { ok = 0; break; }
                MvpStmt* s = &st[ns];
                if (!mvp_uses(q + 2, sc, s->use) || ns + 1 >= nl * 4 + 16) { ok = 0; break; }
                s->p = p; s->n = (size_t)(sc - p); s->isv = 1;
                s->dk[0] = 2; s->di[0] = (u8)idx; s->dm[0] = 15; s->ndef = 1;
                ns++;
                p = sc + 1;
            }
            continue;
        }
        int h = 0;
        for (size_t k = 0; k < sizeof hp / sizeof hp[0]; k++) if (mvp_lit(t, e, hp[k])) h = 1;
        if (!h || !only_v) { ok = 0; break; }
        head[i] = 1;
    }
    size_t kept = 0;
    if (ok) {
        u8 live[5][MVP_REGS];
        memset(live, 0, sizeof live);
        live[1][0] = 15;
        for (size_t k = ns; k-- > 0;) {
            const MvpStmt* s = &st[k];
            int any = 0;
            for (int d = 0; d < s->ndef; d++) any |= live[s->dk[d]][s->di[d]] & s->dm[d];
            if (!any) continue;
            keep[k] = 1; kept++;
            for (int d = 0; d < s->ndef; d++) if (!s->dc[d]) live[s->dk[d]][s->di[d]] &= (u8)~s->dm[d];
            for (int c = 0; c < 5; c++)
                for (int r = 0; r < MVP_REGS; r++) if (s->use[c] >> r & 1) live[c][r] = 15;
        }
        ok = kept < ns;
    }
    if (ok) {
        out = (char*)malloc(fn + ns * 8 + 16);
        if (out) {
            size_t o = 0;
            memcpy(out + o, ls[0], ln[0]); o += ln[0]; out[o++] = '\n';
            for (size_t i = 1; i < endi; i++) if (head[i]) { memcpy(out + o, ls[i], ln[i]); o += ln[i]; out[o++] = '\n'; }
            for (size_t k = 0; k < ns; k++) {
                if (!keep[k]) continue;
                if (st[k].isv) { memcpy(out + o, "    ", 4); o += 4; memcpy(out + o, st[k].p, st[k].n); o += st[k].n; out[o++] = ';'; }
                else { memcpy(out + o, st[k].p, st[k].n); o += st[k].n; }
                out[o++] = '\n';
            }
            const size_t tl = fn - (size_t)(ls[endi] - m);
            memcpy(out + o, ls[endi], tl); o += tl;
            out[o] = 0;
        }
    }
    free((void*)ls); free(ln); free(st); free(keep); free(head);
    return out;
}
/* The decompiled program (or its GPU-fetch form) -> motion-vector VS.
 * prune: drop what cannot reach the position (mv_prune_main); *pruned = 1
 * when that changed the text. */
static char* mv_make_vs_text(const char* base, int prune, int* pruned)
{
    static const char sigA[] = "VSOutput main(VSInput input) {";
    static const char sigB[] = "VSOutput main(uint _vid : SV_VertexID) {";
    const char* m = strstr(base, "VSOutput main(");
    if (!m || strstr(base, "rsx_vtex")) return NULL;     /* vertex texture fetch: not handled */
    const int gfv = !strncmp(m, sigB, sizeof sigB - 1);
    if (!gfv && strncmp(m, sigA, sizeof sigA - 1)) return NULL;
    const size_t pre = (size_t)(m - base);
    char* pm = prune ? mv_prune_main(m) : NULL;
    if (pruned) *pruned = pm != NULL;
    if (pm) m = pm;
    const size_t fn = strlen(m);
    static const char* f1[] = { "VSOutput main(", "uint _vid : SV_VertexID" };
    static const char* t1[] = { "VSOutput mv_cur(", "uint _vid" };
    static const char* f2[] = { "VSOutput main(", "uint _vid : SV_VertexID", "vp_c[", "vp_posscale", "vp_posoffset" };
    static const char* t2[] = { "VSOutput mv_prv(", "uint _vid", "vp_cp[", "vp_pps", "vp_ppo" };
    char* c1 = mv_subst(m, fn, f1, t1, 2);
    char* c2 = mv_subst(m, fn, f2, t2, 5);
    free(pm);
    if (!c1 || !c2) { free(c1); free(c2); return NULL; }
    static const char extra[] =
        "cbuffer VPPrev : register(b3) { float4 vp_cp[512]; float4 vp_pps; float4 vp_ppo; uint4 vp_pbr; };\n"
        "cbuffer MVK : register(b4) { float4 mv_k; };\n"
        "struct MVOut { float4 pos:SV_Position; float4 cur:TEXCOORD0; float4 prv:TEXCOORD1; };\n";
    const char* tail = gfv
        ? "MVOut main(uint _vid : SV_VertexID) { VSOutput a = mv_cur(_vid); VSOutput b = mv_prv(_vid);\n"
        : "MVOut main(VSInput input) { VSOutput a = mv_cur(input); VSOutput b = mv_prv(input);\n";
    static const char tail2[] =
        "    MVOut O; O.pos = a.pos; O.cur = float4(a.pos.xy - mv_k.xy * a.pos.w, a.pos.zw); O.prv = b.pos;\n"
    "    if (mv_k.w > 0.5) { O.cur.z = mv_k.z; O.prv.z = 1e30; } else O.prv.z = mv_k.w < -0.5 ? -1.0 : 0.0; return O; }\n";
    const size_t L = pre + strlen(c1) + strlen(c2) + sizeof extra + strlen(tail) + sizeof tail2 + 16;
    char* out = (char*)malloc(L);
    if (out) {
        size_t o = 0;
        memcpy(out, base, pre); o = pre;
        o += (size_t)sprintf(out + o, "%s%s\n%s\n%s%s", extra, c1, c2, tail, tail2);
    }
    free(c1); free(c2);
    return out;
}

typedef struct { u32 hash; u8 gf, cull, used; ID3D12PipelineState* pso; ID3DBlob* vs; volatile LONG state; } MvPso;   /* state 1 queued, 2 done */
#define MV_PSO_N 4096u
static MvPso s_mv_pso[MV_PSO_N];
typedef struct { u32 hash; u8 gf, used; ID3DBlob* vs; volatile LONG state; char* text; char* full; } MvVs;   /* full: unpruned text (cache lookup only) */   /* state 1 queued, 2 done */
#define MV_VS_N 2048u
static MvVs s_mv_vs[MV_VS_N];
static char* gf_make_text(const char* hlsl, size_t* olen);   /* fwd */

/* v165f: motion-vector VS variants compile on a worker thread -- compiling one
 * on the render thread took up to 0.6 s (the hitch before a fall through the
 * floor). Until it is ready, draws of that program write no motion. */
static SRWLOCK s_mvq_lock = SRWLOCK_INIT;
static u32 s_mvq[MV_VS_N], s_mvq_head, s_mvq_tail;
static HANDLE s_mvq_ev;
/* RSX_FSR_MV_PSO_ASYNC (default 1): the motion PSO for a ready VS is also
 * created on this worker instead of the render thread (a driver PSO compile
 * is 10-100+ ms on first use). Until it is ready the draw writes no motion,
 * exactly as while its VS compiles. 0 = create on the render thread. */
static u32 s_mvpq[MV_PSO_N], s_mvpq_head, s_mvpq_tail;
static ID3D12PipelineState* mv_build_pso(ID3DBlob* vs, int gf, u8 cull, u32 hash);
static int mv_pso_async_on(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RSX_FSR_MV_PSO_ASYNC"); v = (e && e[0] == '0') ? 0 : 1; }
    return v;
}
static DWORD WINAPI mv_worker(LPVOID p)
{
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    /* RSX_FSR_MV_BG=1 (opt-in; default 0 = below normal on any CPU): run FXC at
     * the lowest priority on the last logical CPU (an E-core on hybrid Intel)
     * when there are 8+, so a seconds-long compile can only take that one CPU
     * from the game. Opt-in: a starved compile holds its allocator locks longer. */
    { const char* e = getenv("RSX_FSR_MV_BG");
      if (e && e[0] == '1') {
          char d[48] = "any CPU";
          DWORD_PTR proc = 0, sys = 0;
          SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
          if (GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) && proc) {
              int n = 0, last = -1;
              for (int c = 0; c < 64; c++) if (proc >> c & 1) { n++; last = c; }
              if (n >= 8 && SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << last)) snprintf(d, sizeof d, "CPU %d", last);
          }
          fprintf(stderr, "[FSR] motion-shader worker: lowest priority, %s (RSX_FSR_MV_BG=1)%c", d, 10);
      } }
    for (;;) {
        WaitForSingleObject(s_mvq_ev, INFINITE);
        for (;;) {
            u32 i = 0xFFFFFFFFu, pi = 0xFFFFFFFFu;
            AcquireSRWLockExclusive(&s_mvq_lock);
            if (s_mvq_head != s_mvq_tail) { i = s_mvq[s_mvq_head % MV_VS_N]; s_mvq_head++; }
            else if (s_mvpq_head != s_mvpq_tail) { pi = s_mvpq[s_mvpq_head % MV_PSO_N]; s_mvpq_head++; }
            ReleaseSRWLockExclusive(&s_mvq_lock);
            if (pi != 0xFFFFFFFFu) {
                MvPso* q = &s_mv_pso[pi];
                q->pso = mv_build_pso(q->vs, q->gf, q->cull, q->hash);
                MemoryBarrier();
                InterlockedExchange(&q->state, 2);
                continue;
            }
            if (i == 0xFFFFFFFFu) break;
            MvVs* m = &s_mv_vs[i];
            ID3DBlob *vb = NULL, *e = NULL;
            HRESULT hr = E_FAIL;
            if (m->full) {   /* cached before pruning, or seeded by shaderscan: no FXC */
                hr = shc_compile_ex(m->full, strlen(m->full), "fsr_mv_vs", "main", "vs_5_0", &vb, &e, 1);
                if (FAILED(hr) && vb) { vb->lpVtbl->Release(vb); vb = NULL; }
                if (e) { e->lpVtbl->Release(e); e = NULL; }
                free(m->full); m->full = NULL;
            }
            if (!vb) hr = shc_compile(m->text, strlen(m->text), "fsr_mv_vs", "main", "vs_5_0", &vb, &e);
            if (FAILED(hr) || !vb) {
                static int n = 0; if (n < 4 && ++n) {
                    fprintf(stderr, "[FSR] MV VS compile failed (vs 0x%08X gf %d): %s%c", m->hash, m->gf,
                            e ? (const char*)e->lpVtbl->GetBufferPointer(e) : "?", 10);
                    FILE* f = fopen("logs/fsr_mv_fail.hlsl", "w"); if (f) { fputs(m->text, f); fclose(f); } }
                vb = NULL;
            }
            if (e) e->lpVtbl->Release(e);
            free(m->text); m->text = NULL;
            m->vs = vb;
            MemoryBarrier();
            InterlockedExchange(&m->state, 2);
        }
    }
    return 0;
}
static ID3DBlob* mv_get_vs(int vreal, int gf)
{
    const VPVSEntry* ve = &s_d3d.vp_vs[vreal];
    u32 i = (ve->hash * 2654435761u ^ (u32)gf) & (MV_VS_N - 1u);
    for (u32 n = 0; n < MV_VS_N; n++, i = (i + 1u) & (MV_VS_N - 1u)) {
        if (!s_mv_vs[i].used) break;
        if (s_mv_vs[i].hash == ve->hash && s_mv_vs[i].gf == (u8)gf)
            return s_mv_vs[i].state == 2 ? s_mv_vs[i].vs : NULL;
    }
    if (s_mv_vs[i].used) return NULL;            /* table full */
    MvVs* m = &s_mv_vs[i];
    m->used = 1; m->hash = ve->hash; m->gf = (u8)gf; m->vs = NULL; m->state = 2; m->text = NULL; m->full = NULL;
    if (!ve->src) return NULL;
    char* base = NULL; size_t bl = 0;
    if (gf) { base = gf_make_text(ve->src, &bl); if (!base) return NULL; }
    int pruned = 0;
    char* t = mv_make_vs_text(gf ? base : ve->src, mv_prune_on(), &pruned);
    char* full = pruned ? mv_make_vs_text(gf ? base : ve->src, 0, NULL) : NULL;
    free(base);
    if (!t) { free(full); return NULL; }
    if (!s_mvq_ev) {
        s_mvq_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
        CreateThread(NULL, 1u << 20, mv_worker, NULL, 0, NULL);
    }
    m->text = t; m->full = full; m->state = 1;
    AcquireSRWLockExclusive(&s_mvq_lock);
    s_mvq[s_mvq_tail % MV_VS_N] = i; s_mvq_tail++;
    ReleaseSRWLockExclusive(&s_mvq_lock);
    SetEvent(s_mvq_ev);
    return NULL;
}
static int vmk_ps_init(void);
/* vm: 1 = PORT_MBLUR weapon mask, 2 = cut-out draw (holes discarded against the scene's depth copy) */
static ID3D12PipelineState* mv_get_pso(const D3D12DrawRecord* dr, int rx, int zoff, int vm)
{
    const int cut = vm == 2 && !rx && s_mvc_ps;
    if (vm == 2) vm = 0;
    if (rx && !s_rx_ps) return NULL;
    if (vm && (rx || !vmk_ps_init())) return NULL;
    const int gf = dr->gf ? 1 : 0;
    const int vreal = dr->vs_idx;
    if (vreal < 0 || vreal >= s_d3d.vp_vs_n || s_d3d.vp_vs[vreal].pending) return NULL;
    const u32 hash = s_d3d.vp_vs[vreal].hash;
    const u8 cull = (u8)((dr->cull & 7u) | (rx ? 0x80u : 0u) | (zoff ? 0x40u : 0u) | (vm ? 0x20u : 0u) | (cut ? 0x10u : 0u));
    u32 i = (hash * 2654435761u ^ ((u32)gf << 3 | cull) * 40503u) & (MV_PSO_N - 1u);
    for (u32 n = 0; n < MV_PSO_N; n++, i = (i + 1u) & (MV_PSO_N - 1u)) {
        if (!s_mv_pso[i].used) break;
        if (s_mv_pso[i].hash == hash && s_mv_pso[i].gf == (u8)gf && s_mv_pso[i].cull == cull)
            return s_mv_pso[i].state == 2 ? s_mv_pso[i].pso : NULL;
    }
    if (s_mv_pso[i].used) return NULL;
    ID3DBlob* vs = mv_get_vs(vreal, gf);
    if (!vs) return NULL;                         /* compiling (or failed): retry later, cache nothing */
    MvPso* q = &s_mv_pso[i];
    q->hash = hash; q->gf = (u8)gf; q->cull = cull; q->pso = NULL; q->vs = vs;
    if (mv_pso_async_on() && s_mvq_ev) {
        q->state = 1; q->used = 1;
        AcquireSRWLockExclusive(&s_mvq_lock);
        s_mvpq[s_mvpq_tail % MV_PSO_N] = i; s_mvpq_tail++;
        ReleaseSRWLockExclusive(&s_mvq_lock);
        SetEvent(s_mvq_ev);
        return NULL;
    }
    q->pso = mv_build_pso(vs, gf, cull, hash);
    q->state = 2; q->used = 1;
    return q->pso;
}
static ID3D12PipelineState* mv_build_pso(ID3DBlob* vs, int gf, u8 cull, u32 hash)
{
    const int rx = (cull & 0x80u) != 0, zoff = (cull & 0x40u) != 0, vm = (cull & 0x20u) != 0, cut = (cull & 0x10u) != 0;
    D3D12_INPUT_ELEMENT_DESC il[16];
    for (int k = 0; k < 16; k++) {
        il[k].SemanticName = "ATTR"; il[k].SemanticIndex = k; il[k].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        il[k].InputSlot = 0; il[k].AlignedByteOffset = (UINT)(k * 16);
        il[k].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA; il[k].InstanceDataStepRate = 0;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd; memset(&pd, 0, sizeof pd);
    pd.pRootSignature = s_mv_rs;
    pd.VS.pShaderBytecode = vs->lpVtbl->GetBufferPointer(vs); pd.VS.BytecodeLength = vs->lpVtbl->GetBufferSize(vs);
    { ID3DBlob* ps = vm ? s_vmk_ps : rx ? s_rx_ps : (cut && s_mvc_ps) ? s_mvc_ps : s_mv_ps;
      pd.PS.pShaderBytecode = ps->lpVtbl->GetBufferPointer(ps); pd.PS.BytecodeLength = ps->lpVtbl->GetBufferSize(ps); }
    pd.InputLayout.pInputElementDescs = gf ? NULL : il; pd.InputLayout.NumElements = gf ? 0 : 16;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = (cull & 1u) ? ((cull & 2u) ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_BACK) : D3D12_CULL_MODE_NONE;
    pd.RasterizerState.FrontCounterClockwise = (cull & 4u) ? TRUE : FALSE;
    /* v189: the motion pass tests against the scene's depth (LEQUAL) with its own
     * compile of the game's VS. Trees sway with sin() wind math, and the separate
     * compile rounds a hair differently -- the depth came out 1-2 units behind the
     * scene's in patches, those leaf pixels failed the test and kept "no motion"
     * (patchy ghosting). Pull the motion pass slightly toward the camera.
     * RSX_FSR_MV_BIAS=<D24 units> (default 16, 0 = off). */
    { static int bz = -1; if (bz < 0) { const char* e = getenv("RSX_FSR_MV_BIAS"); bz = e ? atoi(e) : 16; }
      if (bz > 0) { pd.RasterizerState.DepthBias = -bz; pd.RasterizerState.SlopeScaledDepthBias = -2.0f; } }
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = rx ? 0 : D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.BlendState.RenderTarget[1].RenderTargetWriteMask = rx ? 0 : D3D12_COLOR_WRITE_ENABLE_ALL;
    if (rx) {   /* v189: reactive = max over the blended layers */
        D3D12_RENDER_TARGET_BLEND_DESC* b = &pd.BlendState.RenderTarget[2];
        b->BlendEnable = TRUE; b->SrcBlend = b->DestBlend = D3D12_BLEND_ONE; b->BlendOp = D3D12_BLEND_OP_MAX;
        b->SrcBlendAlpha = b->DestBlendAlpha = D3D12_BLEND_ONE; b->BlendOpAlpha = D3D12_BLEND_OP_MAX;
        b->LogicOp = D3D12_LOGIC_OP_NOOP;
        b->RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED;
    }
    pd.BlendState.IndependentBlendEnable = TRUE;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 3; pd.RTVFormats[0] = DXGI_FORMAT_R16G16_FLOAT; pd.RTVFormats[1] = DXGI_FORMAT_R32_FLOAT; pd.RTVFormats[2] = DXGI_FORMAT_R8_UNORM;
    if (vm) {   /* PORT_MBLUR weapon mask: one R8 target */
        memset(&pd.BlendState, 0, sizeof pd.BlendState);
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED;
        pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R8_UNORM; pd.RTVFormats[1] = pd.RTVFormats[2] = DXGI_FORMAT_UNKNOWN;
    }
    pd.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    pd.DepthStencilState.DepthEnable = zoff ? FALSE : TRUE;   /* zoff: a depth-test-off scene draw (RFOM_DLSS_MV_ZOFF) */
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pd.SampleDesc.Count = 1;
    ID3D12PipelineState* pso = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateGraphicsPipelineState(s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&pso))) {
        static int n = 0; if (n < 4 && ++n) fprintf(stderr, "[FSR] MV pipeline failed (vs 0x%08X)%c", hash, 10);
        pso = NULL;
    }
    return pso;
}

/* the motion pass's viewport and scissor for a draw (same rules as fsr_mv_replay, without its statistics) */
static void fsr_mv_vp(const D3D12DrawRecord* dr, float tw, float th, D3D12_VIEWPORT* vpo, D3D12_RECT* sco)
{
    D3D12_VIEWPORT vp = {0, 0, tw, th, 0.0f, 1.0f};
    { static int zr = -1; if (zr < 0) zr = dlss_env_i("RSX_DLSS_MV_ZRANGE", 1, 0, 1);
      if (zr && dr->zmax > dr->zmin && (dr->zmin != 0.0f || dr->zmax != 1.0f)) { vp.MinDepth = dr->zmin; vp.MaxDepth = dr->zmax; } }
    if (dr->vp_w >= 2 && dr->vp_h >= 2 && (float)(dr->vp_x + dr->vp_w) <= tw + 0.5f && (float)(dr->vp_y + dr->vp_h) <= th + 0.5f) {
        vp.TopLeftX = (float)dr->vp_x; vp.TopLeftY = (float)dr->vp_y; vp.Width = (float)dr->vp_w; vp.Height = (float)dr->vp_h; }
    vp.TopLeftX = SCF(vp.TopLeftX); vp.TopLeftY = SCF(vp.TopLeftY); vp.Width = SCF(vp.Width); vp.Height = SCF(vp.Height);
    if (dr->fsr_up > 0.0f && dr->fsr_up < 1.0f) {
        const float u = dr->fsr_up; vp.TopLeftX *= u; vp.TopLeftY *= u; vp.Width *= u; vp.Height *= u; }
    D3D12_RECT sc = {(LONG)(vp.TopLeftX + 0.5f), (LONG)(vp.TopLeftY + 0.5f), (LONG)(vp.TopLeftX + vp.Width + 0.5f), (LONG)(vp.TopLeftY + vp.Height + 0.5f)};
    *vpo = vp; *sco = sc;
}
/* PORT_MBLUR weapon mask: the view-attached draws the motion pass just drew (vl: draw | zoff << 31), again with
 * its vertex programs, root signature and depth test, into the R8 mask only. Cleared on the frame's first use;
 * s_fsr_vmk_fr tells the merge pass the mask belongs to this frame. A pipeline still compiling: draw skipped. */
static void fsr_vmk_pass(const u32* vl, u32 nvl, D3D12_CPU_DESCRIPTOR_HANDLE dsv, const OffRT* rt,
                         D3D12_GPU_VIRTUAL_ADDRESS cbva, D3D12_GPU_VIRTUAL_ADDRESS hva)
{
    ID3D12Device* dv = s_d3d.device;
    if (!s_fsr_vmk || s_fsr_vmk_w != s_fsr_cw || s_fsr_vmk_h != s_fsr_ch) {
        static const float z4[4] = {0, 0, 0, 0};
        if (s_fsr_vmk) { grave_defer(s_fsr_vmk); s_fsr_vmk = NULL; }
        s_fsr_vmk_w = s_fsr_vmk_h = s_fsr_vmk_fr = 0;
        if (!s_fsr_vmk_rtv) {
            D3D12_DESCRIPTOR_HEAP_DESC hd = {0}; hd.NumDescriptors = 1; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            if (FAILED(dv->lpVtbl->CreateDescriptorHeap(dv, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_fsr_vmk_rtv))) { s_fsr_vmk_rtv = NULL; s_vmk_fail = 1; return; }
        }
        s_fsr_vmk = fsr_tex(s_fsr_cw, s_fsr_ch, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, z4);
        if (!s_fsr_vmk) { fprintf(stderr, "[FSR] motion blur weapon mask: allocation failed -- mask off%c", 10); s_vmk_fail = 1; return; }
        s_fsr_vmk_st = D3D12_RESOURCE_STATE_RENDER_TARGET; s_fsr_vmk_w = s_fsr_cw; s_fsr_vmk_h = s_fsr_ch;
        D3D12_CPU_DESCRIPTOR_HANDLE h; s_fsr_vmk_rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_fsr_vmk_rtv, &h);
        dv->lpVtbl->CreateRenderTargetView(dv, s_fsr_vmk, NULL, h);
        fprintf(stderr, "[FSR] motion blur weapon mask: %ux%u (view-attached draws stay sharp)%c", s_fsr_cw, s_fsr_ch, 10);
    }
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    D3D12_CPU_DESCRIPTOR_HANDLE vh; s_fsr_vmk_rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_fsr_vmk_rtv, &vh);
    fsr_barrier(s_fsr_vmk, &s_fsr_vmk_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (s_fsr_vmk_fr != s_fsr_frame_r + 1u) {
        static const float z4[4] = {0, 0, 0, 0};
        cl->lpVtbl->ClearRenderTargetView(cl, vh, z4, 0, NULL);
        s_fsr_vmk_fr = s_fsr_frame_r + 1u;
    }
    cl->lpVtbl->OMSetRenderTargets(cl, 1, &vh, FALSE, &dsv);
    const float tw = (float)rt->w, th = (float)rt->h;
    ID3D12PipelineState* last = NULL;
    for (u32 i = 0; i < nvl; i++) {
        const u32 d = vl[i] & 0x7FFFFFFFu; const int zoff = (vl[i] >> 31) != 0;
        const D3D12DrawRecord* dr = &T_DRAWS[d];
        ID3D12PipelineState* pso = mv_get_pso(dr, 0, zoff, 1);
        if (!pso) continue;
        if (pso != last) { cl->lpVtbl->SetPipelineState(cl, pso); last = pso; }
        D3D12_VIEWPORT vp; D3D12_RECT sc; fsr_mv_vp(dr, tw, th, &vp, &sc);
        cl->lpVtbl->RSSetViewports(cl, 1, &vp);
        cl->lpVtbl->RSSetScissorRects(cl, 1, &sc);
        cl->lpVtbl->SetGraphicsRootConstantBufferView(cl, 0, cbva + ((u64)T_PARITY * MAX_DRAWS + dr->cb_slot) * VP_CB_STRIDE);
        cl->lpVtbl->SetGraphicsRootConstantBufferView(cl, 1, hva + dr->fsr_prev);
        { float k[4] = { dr->fsr_jnx, dr->fsr_jny, (float)d, s_fsr_ab == 5 ? 1.0f : 0.0f };
          if (s_cf_armed && dr->fsr_mt == 0) k[3] = -1.0f;
          else if (s_cf_armed && dr->fsr_mt == 5) k[3] = -2.0f;
          cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, 3, 4, k, 0); }
        if (dr->ib_count && s_vp_ib)
            cl->lpVtbl->DrawIndexedInstanced(cl, dr->ib_count, 1, dr->ib_first, dr->gf ? 0 : (INT)(dr->vb_byte_offset / 256), 0);
        else
            cl->lpVtbl->DrawInstanced(cl, dr->vertex_count, 1, dr->vb_byte_offset / 256, 0);
    }
}

/* The motion pass's filter for one draw, in the pass's order (st: count into
 * s_mvs_st and the n* counters). 1 = a candidate: drawn once its motion
 * pipeline is ready (rx: reactive only; zoff: drawn untested). R1_MV_MRT's
 * scene-pass check uses the same function, so both agree on every draw. */
static int mv_classify(const D3D12DrawRecord* dr, const OffRT* rt, int* rxo, int* zoffo, int st,
                       u32* ncut, u32* nrx, u32* nmul)
{
    if (!dr->is_vp || dr->is_clear || dr->fsr != 1 || !dr->fp_addr) return 0;
    if (dr->topology != RSX_TOPOLOGY_TRIANGLES) return 0;
    /* blended: no motion -- except blending set to ONE,ZERO (= replace), which is
     * opaque: v188, outdoor terrain is drawn that way and had no motion/depth
     * (ground smeared under FSR). Blend key: bit0 on, src bits 1-5, dst 6-10. */
    const int rx = (dr->blend_key & 1u) && !(((dr->blend_key >> 1) & 31u) == 2u && ((dr->blend_key >> 6) & 31u) == 1u);
    if (st && s_fsr_done) s_mvs_st[MVS_LATE]++;   /* after the upscaler ran: too late for this frame's motion (counted only) */
    if (rx && fsr_rx_val() <= 0.0f) { if (st) s_mvs_st[MVS_BLEND_RX]++; return 0; }   /* v189: blended -> reactive mask only */
    /* Modulating blends (src DEST_COLOR/DEST_ALPHA/ZERO, dst ZERO/ONE/SRC_COLOR/SRC_ALPHA,
     * op ADD) only scale the colour already there: the shadow-map receive pass re-draws
     * the world with DEST_COLOR,ZERO (~95 draws, 75% of the screen in Grimsby). Marked
     * reactive, they told the upscaler to favour the jittered current frame almost
     * everywhere (boiling/shimmer). What they multiply in moves with the surface below,
     * whose motion is already written: skipped. RSX_FSR_RX_MUL=1 = old behaviour. */
    if (rx) {
        static int rm = -1; if (rm < 0) { const char* e = getenv("RSX_FSR_RX_MUL"); rm = e ? atoi(e) : 0; }
        const u32 bs = (dr->blend_key >> 1) & 31u, bd = (dr->blend_key >> 6) & 31u, bo = (dr->blend_key >> 21) & 7u;
        if (!rm && bo == 1u && (bs == 1u || bs == 7u || bs == 9u) && (bd == 1u || bd == 2u || bd == 3u || bd == 5u)) {
            if (st) { (*nmul)++; s_mvs_st[MVS_MODUL]++; } return 0; }
        if (st) { (*nrx)++; s_mvs_st[MVS_BLEND_RX]++; }
    }
    /* v184i: colour writes off = occlusion-query boxes / depth-only passes
     * (185 per frame in the Grimsby factory). Not part of the picture; each
     * box stamped its own (mismatched) motion over what was behind it --
     * over half of the bad motion pixels. */
    /* v189: ...but a colour-off draw that WRITES depth is a depth pre-pass: the
     * trash heaps (and other soft-edged props) lay their depth down colour-off,
     * then draw their colour blended with depth writes off. Skipping both left
     * no motion there -- and their depth hid the floor behind them too, so the
     * whole heap kept "still, far" and smeared. Occlusion boxes don't write
     * depth. RSX_FSR_MV_ZPRE=0 = skip every colour-off draw (v188). */
    { static int zp = -1; if (zp < 0) { const char* e = getenv("RSX_FSR_MV_ZPRE"); zp = e ? atoi(e) : 1; }
      if ((dr->cmask & 0xFu) == 0u && !(zp && (dr->cull & 0x400u) && (dr->cull & 0x200u))) { if (st) s_mvs_st[MVS_COLOUR_OFF]++; return 0; } }
    /* depth test off: skipped (v165), except -- RFOM_DLSS_MV_ZOFF=1 with the camera
     * fill on -- an opaque, colour-writing, non-cutout one: what it draws is what
     * the screen shows there (a camera-attached weapon / sky drawn depth-off), so it
     * writes its own motion, untested; else the fill would give it the camera
     * motion of the depth behind it. */
    int zoff = 0;
    if ((dr->cull & 0x100u) && !(dr->cull & 0x200u)) {
        if (!(s_cf_armed && dlss_mv_zoff() && !rx && (dr->cmask & 7u) &&
              !((dr->alpha_ctl >> 16) & 1u) && !fp_kil_has(dr->fp_addr))) { if (st) s_mvs_st[MVS_DEPTH_OFF]++; return 0; }
        zoff = 1;
    }
    /* v184: alpha-cutout draws (alpha test or KIL in the program). The
     * motion PS has no cutout, so a grass card / fence / branch quad wrote
     * its motion and depth over the background showing through its holes:
     * ghost trails around grass and crawling far edges. Skipped, the holes
     * keep the motion of what is behind them. RSX_FSR_MV_CUTOUT=1 = old. */
    { static int co = -1; if (co < 0) { const char* e = getenv("RSX_FSR_MV_CUTOUT"); co = e ? atoi(e) : 1; }   /* v188: on (cut-outs had no motion -> foliage smeared) */
      if (!co && (((dr->alpha_ctl >> 16) & 1u) || fp_kil_has(dr->fp_addr))) { if (st) { (*ncut)++; s_mvs_st[MVS_CUTOUT]++; } return 0; } }
    if (dr->vp_w && dr->vp_w < rt->w) { if (st) s_mvs_st[MVS_SUBVP]++; return 0; }   /* sub-viewport pass */
    if (fpkill_match(dr->fp_addr)) { if (st) s_mvs_st[MVS_FPKILL]++; return 0; }
    if (!dr->ib_count && !dr->vertex_count) return 0;
    *rxo = rx; *zoffo = zoff;
    return 1;
}

/* R1_MV_MRT (rsx_mv_mrt.inc) */
static void mrt_frame_clear(const float* zc);
static int mrt_shadow_rtv(D3D12_CPU_DESCRIPTOR_HANDLE* out2);
static int mrt_stamped(u32 d);
static void mrt_note_replay(u32 nmrt);
static void mrt_diff_capture(void);
static void mrt_seg_end(void);

/* The motion targets as render targets, cleared on the frame's first use (the
 * motion pass, or R1_MV_MRT's first scene draw that writes them). */
static void fsr_mv_begin(void)
{
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    fsr_barrier(s_fsr_mv, &s_fsr_mv_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    fsr_barrier(s_fsr_z, &s_fsr_z_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    fsr_barrier(s_fsr_rx, &s_fsr_rx_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!s_fsr_mv_started) {
        static const float z4[4] = {0, 0, 0, 0}, o4[4] = {1, 1, 1, 1}, s4[4] = {4, 4, 4, 4};
        /* RFOM_DLSS_CAM: depth cleared to the "nothing wrote here" sentinel for the camera fill */
        s_cf_armed = dlss_cam_exact() && s_fsr_ab != 4 && s_fsr_ab != 5 && fsr_dbg_view() != 3 && cf_init();   /* no fill = no sentinels */
        s_cf_zi = s_cf_rti = -1;
        cl->lpVtbl->ClearRenderTargetView(cl, fsr_rtv(0), z4, 0, NULL);
        cl->lpVtbl->ClearRenderTargetView(cl, fsr_rtv(1), s_cf_armed ? s4 : o4, 0, NULL);
        cl->lpVtbl->ClearRenderTargetView(cl, fsr_rtv(2), z4, 0, NULL);
        mrt_frame_clear(s_cf_armed ? s4 : o4);
        s_fsr_mv_started = 1;
    }
}

/* Cut-out draws (alpha test / KIL) in the motion pass. Its PS has no cut-out, so a
 * grass card / fence / branch quad wrote its depth and motion over everything behind
 * its transparent parts that it is in front of: invisible spikes and wedges of wrong
 * motion over walls and ground (DLSS-G dev overlay + mvdump; gone with
 * RSX_FSR_MV_CUTOUT=0, which instead smears the foliage itself). Now such a draw
 * keeps a pixel only where its depth is the scene's (the game's alpha test kept
 * it there): the scene depth is copied to a buffer the cut-out PS reads.
 * RSX_FSR_MV_CUTZ=<D24 units> tolerance (default 64; 0 = off, the old full card). */
static ID3D12Resource* s_mvc_buf; static u64 s_mvc_size; static D3D12_RESOURCE_STATES s_mvc_st;
static u32 s_mvc_pitch; static int s_mvc_fail;
static u32 s_mvc_st_n[2];   /* statistics: replays with cut-out draws filtered / unfiltered (no depth) */
static float mvc_tol(void)
{
    static float t = -1.0f;
    if (t < 0.0f) { const char* e = getenv("RSX_FSR_MV_CUTZ"); int u = e ? atoi(e) : 64; if (u < 0) u = 0; if (u > 1000000) u = 1000000;
                    t = (float)u / 16777215.0f;
                    fprintf(stderr, "[FSR] motion pass cut-out draws: %s%c", u ? "holes discarded against the scene depth" : "full card (RSX_FSR_MV_CUTZ=0)", 10); }
    return t;
}
static int mvc_is_cut(const D3D12DrawRecord* dr) { return ((dr->alpha_ctl >> 16) & 1u) || fp_kil_has(dr->fp_addr); }
/* copy the depth surface behind dsv into s_mvc_buf; 1 = done (buffer in SRV state) */
static int mvc_copy_depth(D3D12_CPU_DESCRIPTOR_HANDLE dsv, int rtslot)
{
    if (s_mvc_fail || !s_mvc_ps || mvc_tol() <= 0.0f) return 0;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    int zi = -1, rti = -1;
    if (s_zt_heap && s_zt_inc) {
        const SIZE_T z0 = zt_handle(0).ptr;
        if (dsv.ptr >= z0 && (dsv.ptr - z0) % s_zt_inc == 0 && (dsv.ptr - z0) / s_zt_inc < MAX_ZETA) zi = (int)((dsv.ptr - z0) / s_zt_inc);
    }
    ID3D12Resource* zr = NULL;
    if (zi >= 0 && s_zt[zi].res) zr = s_zt[zi].res;
    else if (rtslot >= 0 && s_rtdepth[rtslot] && dsv.ptr == rt_dsv_handle_peek(rtslot).ptr) { rti = rtslot; zr = s_rtdepth[rtslot]; zi = -1; }
    if (!zr) return 0;
    D3D12_RESOURCE_DESC dd; zr->lpVtbl->GetDesc(zr, &dd);
    if (dd.Format != DXGI_FORMAT_R24G8_TYPELESS && dd.Format != DXGI_FORMAT_D24_UNORM_S8_UINT) return 0;
    if (dd.Width < s_fsr_cw || dd.Height < s_fsr_ch) return 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp; UINT nrows = 0; UINT64 rowb = 0, total = 0;
    s_d3d.device->lpVtbl->GetCopyableFootprints(s_d3d.device, &dd, 0, 1, 0, &fp, &nrows, &rowb, &total);
    if (!total || fp.Footprint.RowPitch % 4u) return 0;
    if (!s_mvc_buf || s_mvc_size < total) {
        if (s_mvc_buf) { grave_defer(s_mvc_buf); s_mvc_buf = NULL; }
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC bd = {0};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
        bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                                 NULL, &IID_ID3D12Resource, (void**)&s_mvc_buf))) {
            s_mvc_buf = NULL; s_mvc_fail = 1;
            fprintf(stderr, "[FSR] motion pass cut-out depth copy: buffer allocation failed -- full cards%c", 10);
            return 0;
        }
        s_mvc_size = total; s_mvc_st = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    fsr_barrier(s_mvc_buf, &s_mvc_st, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_RESOURCE_STATES was;
    if (zi >= 0) { was = s_zt[zi].st; zt_transition(zi, D3D12_RESOURCE_STATE_COPY_SOURCE); }
    else { was = s_rtdepth_st[rti]; rt_depth_transition(rti, D3D12_RESOURCE_STATE_COPY_SOURCE); }
    D3D12_TEXTURE_COPY_LOCATION src = {0}, dst = {0};
    src.pResource = zr; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
    dst.pResource = s_mvc_buf; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp;
    cl->lpVtbl->CopyTextureRegion(cl, &dst, 0, 0, 0, &src, NULL);
    if (zi >= 0) zt_transition(zi, was); else rt_depth_transition(rti, was);
    fsr_barrier(s_mvc_buf, &s_mvc_st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    s_mvc_pitch = fp.Footprint.RowPitch / 4u;
    { static int lg; if (!lg) { lg = 1; fprintf(stderr, "[FSR] motion pass cut-out filter live: depth %llux%u copied (pitch %u)%c", (unsigned long long)dd.Width, dd.Height, s_mvc_pitch, 10); } }
    return 1;
}

/* Re-run draws [d0, d1) of the current batch that belong to the jittered
 * scene, into the motion / depth targets, against the scene's depth. The
 * caller's OM bindings are clobbered; the graphics root signature and the
 * GPU-fetch SRV are restored.
 * R1_MV_MRT=1: draws that already wrote their motion from the scene pass
 * (mrt_stamped) are not drawn again. =2: the full pass as before, then the
 * same mixed pass into the shadow targets, for the per-pixel comparison. */
static void fsr_mv_replay(u32 d0, u32 d1, D3D12_CPU_DESCRIPTOR_HANDLE dsv, int rtslot)
{
    mrt_seg_end();   /* R1_MV_MRT: the scene pass stops writing motion; its stamps stay readable */
    if (rtslot < 0 || !fsr_live() || !mv_init()) return;
    const OffRT* rt = &s_d3d.off_rt[rtslot];
    if (SC(rt->w) != s_fsr_cw || SC(rt->h) != s_fsr_ch) return;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    fsr_mv_begin();
    D3D12_CPU_DESCRIPTOR_HANDLE rh[3] = { fsr_rtv(0), fsr_rtv(1), fsr_rtv(2) };
    if (s_fsr_ab == 4) return;   /* v184 diag: no motion / depth data (cleared: still, far) */
    if (s_cf_armed) {   /* which depth surface the scene (and this pass) tests against: the fill reads it */
        s_cf_zi = s_cf_rti = -1;
        if (s_zt_heap && s_zt_inc) {
            const SIZE_T z0 = zt_handle(0).ptr;
            if (dsv.ptr >= z0 && (dsv.ptr - z0) % s_zt_inc == 0 && (dsv.ptr - z0) / s_zt_inc < MAX_ZETA) {
                s_cf_zi = (int)((dsv.ptr - z0) / s_zt_inc); s_cf_zoff = s_zt[s_cf_zi].off; }
        }
        if (s_cf_zi < 0 && s_rtdepth[rtslot] && dsv.ptr == rt_dsv_handle_peek(rtslot).ptr) s_cf_rti = rtslot;
    }
    const int gtq = fsr_gt_begin(0);
    int mvc = 0;   /* cut-out draws in this batch: the scene depth copied for their PS */
    if (s_mvc_ps && mvc_tol() > 0.0f) {
        u32 a = 0, b = 0, c = 0;
        for (u32 d = d0; d < d1 && d < MAX_DRAWS; d++) {
            int rx0 = 0, zo0 = 0;
            if (mv_classify(&T_DRAWS[d], rt, &rx0, &zo0, 0, &a, &b, &c) && !rx0 && !zo0 && mvc_is_cut(&T_DRAWS[d])) { mvc = 1; break; }
        }
        if (mvc) { mvc = mvc_copy_depth(dsv, rtslot); s_mvc_st_n[mvc ? 0 : 1]++; }
    }
    s_rs_epoch++;   /* root signature and pipeline change: the replay's state filter must rebind */
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_mv_rs);
    if (mvc) {
        const u32 k2[2] = { s_mvc_pitch, 0u }; u32 kk[2]; memcpy(kk, k2, sizeof kk);
        const float tol = mvc_tol(); memcpy(&kk[1], &tol, 4);
        cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, 4, 2, kk, 0);
        cl->lpVtbl->SetGraphicsRootShaderResourceView(cl, 5, s_mvc_buf->lpVtbl->GetGPUVirtualAddress(s_mvc_buf));
    }
    if (s_gf_buf)
        cl->lpVtbl->SetGraphicsRootShaderResourceView(cl, 2, s_gf_buf->lpVtbl->GetGPUVirtualAddress(s_gf_buf) + (u64)T_PARITY * GF_CAP);
    const D3D12_GPU_VIRTUAL_ADDRESS cbva = s_d3d.vp_cb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_cb);
    const D3D12_GPU_VIRTUAL_ADDRESS hva = s_fsr_hist->lpVtbl->GetGPUVirtualAddress(s_fsr_hist);
    const float tw = (float)rt->w, th = (float)rt->h;
    u32 n = 0, ncut = 0, nrx = 0, nmul = 0, nmrt = 0;
    const int vmk = fsr_vmk_env() && fsr_mblur() > 0 && !fsr_dbg_view() && !s_vmk_fail;   /* PORT_MBLUR weapon mask: draws noted only */
    static u32 s_vml[512]; u32 nvm = 0;
    const int mrt = mrt_env();
    const int npass = mrt == 2 ? 2 : 1;
    for (int pass = 0; pass < npass; pass++) {
        const int mix = mrt == 1 || pass == 1;   /* stamped draws already wrote these targets */
        if (pass == 0) cl->lpVtbl->OMSetRenderTargets(cl, 3, rh, FALSE, &dsv);
        else {
            D3D12_CPU_DESCRIPTOR_HANDLE sh[3];
            if (!mrt_shadow_rtv(sh)) break;
            sh[2] = rh[2];   /* reactive: not drawn in this pass */
            cl->lpVtbl->OMSetRenderTargets(cl, 3, sh, FALSE, &dsv);
        }
        ID3D12PipelineState* last = NULL;
        for (u32 d = d0; d < d1 && d < MAX_DRAWS; d++) {
            const D3D12DrawRecord* dr = &T_DRAWS[d];
            int rx = 0, zoff = 0;
            if (!mv_classify(dr, rt, &rx, &zoff, pass == 0, &ncut, &nrx, &nmul)) continue;
            if (pass && rx) continue;
            ID3D12PipelineState* pso = mv_get_pso(dr, rx, zoff, (mvc && !rx && !zoff && mvc_is_cut(dr)) ? 2 : 0);
            if (!pso) { if (!pass) s_mvs_st[MVS_NOPSO]++; continue; }   /* still compiling, or a vertex-texture program (no motion VS) */
            if (!rx && !pass) s_mvs_st[MVS_DRAWN]++;
            if (mix && !rx && mrt_stamped(d)) {
                if (!pass) { nmrt++; n++; if (vmk && dr->fsr_vm && nvm < 512u) s_vml[nvm++] = d | (zoff ? 0x80000000u : 0u); }
                continue;
            }
            if (pso != last) { cl->lpVtbl->SetPipelineState(cl, pso); last = pso; }
            D3D12_VIEWPORT vp = {0, 0, tw, th, 0.0f, 1.0f};
            /* CLIP_MIN/MAX: the draw's VS remaps z into the range (vp_record_cb_impl) and the scene replay's viewport
             * maps it back; so must this one, or such a draw (e.g. a depth-range viewmodel) lands at the wrong depth,
             * fails the test against the scene and keeps the camera motion of what is behind it.
             * RSX_DLSS_MV_ZRANGE=0 = the old 0..1 viewport. */
            { static int zr = -1; if (zr < 0) zr = dlss_env_i("RSX_DLSS_MV_ZRANGE", 1, 0, 1);
              if (zr && dr->zmax > dr->zmin && (dr->zmin != 0.0f || dr->zmax != 1.0f)) { vp.MinDepth = dr->zmin; vp.MaxDepth = dr->zmax; if (!pass) s_fsr_st_zr++; } }
            if (dr->vp_w >= 2 && dr->vp_h >= 2 && (float)(dr->vp_x + dr->vp_w) <= tw + 0.5f && (float)(dr->vp_y + dr->vp_h) <= th + 0.5f) {
                vp.TopLeftX = (float)dr->vp_x; vp.TopLeftY = (float)dr->vp_y; vp.Width = (float)dr->vp_w; vp.Height = (float)dr->vp_h; }
            vp.TopLeftX = SCF(vp.TopLeftX); vp.TopLeftY = SCF(vp.TopLeftY); vp.Width = SCF(vp.Width); vp.Height = SCF(vp.Height);
            if (dr->fsr_up > 0.0f && dr->fsr_up < 1.0f) {   /* DLSS upscaling: same corner as the colour draw */
                const float u = dr->fsr_up; vp.TopLeftX *= u; vp.TopLeftY *= u; vp.Width *= u; vp.Height *= u; }
            D3D12_RECT sc = {(LONG)(vp.TopLeftX + 0.5f), (LONG)(vp.TopLeftY + 0.5f), (LONG)(vp.TopLeftX + vp.Width + 0.5f), (LONG)(vp.TopLeftY + vp.Height + 0.5f)};
            cl->lpVtbl->RSSetViewports(cl, 1, &vp);
            cl->lpVtbl->RSSetScissorRects(cl, 1, &sc);
            cl->lpVtbl->SetGraphicsRootConstantBufferView(cl, 0, cbva + ((u64)T_PARITY * MAX_DRAWS + dr->cb_slot) * VP_CB_STRIDE);
            cl->lpVtbl->SetGraphicsRootConstantBufferView(cl, 1, hva + dr->fsr_prev);
            { float k[4] = { dr->fsr_jnx, dr->fsr_jny, (float)d, s_fsr_ab == 5 ? 1.0f : 0.0f };
              if (fsr_dbg_view() == 3 && s_fsr_ab != 5) { k[2] = 10.0f + (float)dr->fsr_mt; k[3] = 1.0f; }
              else if (s_cf_armed && dr->fsr_mt == 0 && !rx) k[3] = -1.0f;   /* no match: camera motion at its depth (fill) */
              else if (s_cf_armed && dr->fsr_mt == 5 && !rx) k[3] = -2.0f;   /* ambiguous match: camera motion if the frame has one, else its own */
              cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, 3, 4, k, 0); }
            if (dr->ib_count && s_vp_ib)
                cl->lpVtbl->DrawIndexedInstanced(cl, dr->ib_count, 1, dr->ib_first, dr->gf ? 0 : (INT)(dr->vb_byte_offset / 256), 0);
            else
                cl->lpVtbl->DrawInstanced(cl, dr->vertex_count, 1, dr->vb_byte_offset / 256, 0);
            if (!pass) {
                n++;
                if (vmk && dr->fsr_vm && !rx && nvm < 512u) s_vml[nvm++] = d | (zoff ? 0x80000000u : 0u);
            }
        }
    }
    if (mrt) mrt_note_replay(nmrt);
    if (nvm) fsr_vmk_pass(s_vml, nvm, dsv, rt, cbva, hva);   /* after the motion pass: its targets are final */
    fsr_gt_end(gtq);
    { static int lg = 0; if (lg < 6 && n) { lg++; fprintf(stderr, "[FSR] motion pass: %u draws (%u cutout skipped, %u blended -> reactive, %u modulating skipped)%c", n, ncut, nrx, nmul, 10); } }
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_d3d.vp_root_sig);
    if (s_gf_buf)
        cl->lpVtbl->SetGraphicsRootShaderResourceView(cl, 3, s_gf_buf->lpVtbl->GetGPUVirtualAddress(s_gf_buf) + (u64)T_PARITY * GF_CAP);
}
static uint32_t fsr_ffx_fmt(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:     return FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM:     return FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R10G10B10A2_UNORM:  return FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R11G11B10_FLOAT:    return FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT;
    case DXGI_FORMAT_R16G16_FLOAT:       return FFX_API_SURFACE_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R32_FLOAT:          return FFX_API_SURFACE_FORMAT_R32_FLOAT;
    default:                             return FFX_API_SURFACE_FORMAT_UNKNOWN;
    }
}
static struct FfxApiResource fsr_res(ID3D12Resource* r, DXGI_FORMAT f, u32 w, u32 h, uint32_t usage, uint32_t state)
{
    struct FfxApiResource x; memset(&x, 0, sizeof x);
    x.resource = r; x.state = state;
    x.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    x.description.format = fsr_ffx_fmt(f);
    x.description.width = w; x.description.height = h; x.description.depth = 1;
    x.description.mipCount = 1; x.description.flags = FFX_API_RESOURCE_FLAGS_NONE; x.description.usage = usage;
    return x;
}

/* v165d: copy FSR's colour back over the scene WITHOUT its alpha: the game
 * keeps a mask in the scene surface's alpha that its composite uses, and FSR
 * writes its own alpha (the first builds showed only the HUD on black). */
static ID3D12DescriptorHeap* s_mg_heap; static ID3D12RootSignature* s_mg_rs;
static ID3D12PipelineState* s_mg_pso; static u32 s_mg_fmt; static int s_mg_fail;
static const char s_mg_hlsl[] =
"Texture2D src : register(t0);\n"
"Texture2D<float2> mvt : register(t1);\n"
"Texture2D<float> zt : register(t2);\n"
"Texture2D<float> vmk : register(t3);\n"   /* PORT_MBLUR weapon mask (render size; valid when k.z > 0.5 in the blur path) */
"cbuffer K : register(b0) { float4 k; };\n"   /* x: RSX_DLSS_DEBUG view, y: render/output, z: motion scale (blur: weapon mask valid), w: PORT_MBLUR strength */
"float4 vs(uint i : SV_VertexID) : SV_Position { float2 t = float2((i << 1) & 2, i & 2); return float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
"float4 ps(float4 p : SV_Position) : SV_Target {\n"
"    float4 c = src.Load(int3(p.xy, 0));\n"
"    if (k.x < 0.5) {\n"
"        if (k.w <= 0.0) return c;\n"   /* PORT_MBLUR: blur along this pixel's own motion (UV, towards the previous frame) */
"        float W, H; src.GetDimensions(W, H);\n"
"        float rW, rH; mvt.GetDimensions(rW, rH);\n"
"        int2 qm = int2(rW, rH) - 1;\n"
"        if (k.z > 0.5 && vmk.Load(int3(min(int2(p.xy * k.y), qm), 0)) > 0.5) return c;\n"   /* the weapon / arms stay sharp */
"        float2 mc = mvt.Load(int3(min(int2(p.xy * k.y), qm), 0));\n"
"        float2 d = mc * float2(W, H) * k.w;\n"
"        float len = length(d), mx = W * 0.05;\n"
"        if (len > mx) { d *= mx / len; len = mx; }\n"
"        if (len < 0.75) return c;\n"
"        float lc = length(mc);\n"
"        float3 acc = c.rgb; float ws = 1.0;\n"
"        [unroll] for (int i = 0; i < 8; i++) {\n"
"            float t = ((float)i + 0.5) / 8.0 - 0.5;\n"
"            float2 sp = clamp(p.xy + d * t, float2(0, 0), float2(W, H) - 1.0);\n"
"            float2 mt = mvt.Load(int3(min(int2(sp * k.y), qm), 0));\n"   /* a tap that moves less (the weapon, a target tracked by the camera) is in front: keep it out */
"            float w = saturate(length(mt) / max(lc, 1e-6));\n"
"            if (k.z > 0.5 && vmk.Load(int3(min(int2(sp * k.y), qm), 0)) > 0.5) w = 0.0;\n"   /* nor smear into the background */
"            acc += src.Load(int3(int2(sp), 0)).rgb * w; ws += w;\n"
"        }\n"
"        return float4(acc / ws, c.a);\n"
"    }\n"
"    int3 q = int3(int2(p.xy * k.y), 0);\n"
"    float3 l = dot(c.rgb, float3(0.299, 0.587, 0.114)) * 0.35;\n"
"    float z = zt.Load(q);\n"
"    if (k.x < 1.5) { float2 m = mvt.Load(q); float3 o = l + float3(saturate(abs(m.x) * k.z), saturate(abs(m.y) * k.z), 0);\n"
"                     if (m.x == 0 && m.y == 0) o.b += 0.5; return float4(o, c.a); }\n"
"    if (k.x < 2.5) { if (z >= 1.0) return float4(0.8, 0, 0.8, c.a); float g = 1.0 - pow(saturate(z), 64.0); return float4(g, g, g, c.a); }\n"
"    if (z < 9.5) return float4(l, c.a);\n"
"    int t = (int)(z - 9.5);\n"
"    float3 mc = t == 1 ? float3(0, 1, 0) : t == 2 ? float3(0, 1, 1) : t == 3 ? float3(1, 1, 0) : t == 4 ? float3(0.2, 0.4, 1) : t == 5 ? float3(1, 0.5, 0) :\n"
"               t == 6 ? float3(1, 0, 1) : t == 7 ? float3(1, 1, 1) : t == 8 ? float3(0.6, 0.3, 1) : float3(1, 0, 0);\n"
"    return float4(l + mc * 0.6, c.a);\n"
"}\n";
/* PORT_MBLUR=0..100 (default 0 = off, the PS3 look): remaster motion blur in the merge pass above, along the
 * motion vectors the upscaler was given (needs FSR 3.1 / DLSS / XeSS on). Strength in percent of one frame's motion,
 * capped at 5% of the screen width. Runs before the HUD (the scene surface, not the swap chain); off on frames the
 * upscaler resets (camera cuts, frame gaps). Weapon / arms: the draws whose key is view-attached (fsr_key_near, or
 * matched as view-locked) are re-drawn into a mask after the motion pass (fsr_vmk_pass, only while this is on); the
 * blur skips masked pixels and gives masked taps no weight. Without a mask this frame (objmv off, pipelines still
 * compiling) taps that move less than the pixel are only weighted down. port_mblur_set():
 * live change (in-game menu). */
static volatile int s_mblur = -1;
static int fsr_mblur(void)
{
    if (s_mblur < 0) { const char* e = getenv("PORT_MBLUR"); int v = e && *e ? atoi(e) : 0; s_mblur = v < 0 ? 0 : v > 100 ? 100 : v; }
    return s_mblur;
}
void port_mblur_set(int pct) { s_mblur = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
int port_mblur_get(void) { return fsr_mblur(); }
static int fsr_merge(int slot, int reset)
{
    OffRT* rt = &s_d3d.off_rt[slot];
    ID3D12Device* dv = s_d3d.device;
    if (s_mg_fail) return 0;
    if (!s_mg_heap) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {0}; hd.NumDescriptors = 4; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        D3D12_DESCRIPTOR_RANGE rg = {0}; rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg.NumDescriptors = 4;
        D3D12_ROOT_PARAMETER rp[2]; memset(rp, 0, sizeof rp);
        rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rp[0].DescriptorTable.NumDescriptorRanges = 1; rp[0].DescriptorTable.pDescriptorRanges = &rg;
        rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[1].Constants.ShaderRegister = 0; rp[1].Constants.Num32BitValues = 4;
        rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd = {0}; rd.NumParameters = 2; rd.pParameters = rp;
        ID3DBlob *sig = NULL, *err = NULL;
        if (FAILED(dv->lpVtbl->CreateDescriptorHeap(dv, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_mg_heap)) ||
            FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
            FAILED(dv->lpVtbl->CreateRootSignature(dv, 0, sig->lpVtbl->GetBufferPointer(sig), sig->lpVtbl->GetBufferSize(sig),
                                                   &IID_ID3D12RootSignature, (void**)&s_mg_rs))) {
            fprintf(stderr, "[FSR] merge pass setup failed%c", 10); s_mg_fail = 1; return 0; }
        sig->lpVtbl->Release(sig);
    }
    if (!s_mg_pso || s_mg_fmt != rt->dxgi) {
        ID3DBlob *vb = NULL, *pb = NULL, *e = NULL;
        if (FAILED(D3DCompile(s_mg_hlsl, sizeof s_mg_hlsl - 1, "fsr_merge", NULL, NULL, "vs", "vs_5_0", 0, 0, &vb, &e)) ||
            FAILED(D3DCompile(s_mg_hlsl, sizeof s_mg_hlsl - 1, "fsr_merge", NULL, NULL, "ps", "ps_5_0", 0, 0, &pb, &e))) {
            fprintf(stderr, "[FSR] merge shader: %s%c", e ? (const char*)e->lpVtbl->GetBufferPointer(e) : "?", 10);
            s_mg_fail = 1; return 0; }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd; memset(&pd, 0, sizeof pd);
        pd.pRootSignature = s_mg_rs;
        pd.VS.pShaderBytecode = vb->lpVtbl->GetBufferPointer(vb); pd.VS.BytecodeLength = vb->lpVtbl->GetBufferSize(vb);
        pd.PS.pShaderBytecode = pb->lpVtbl->GetBufferPointer(pb); pd.PS.BytecodeLength = pb->lpVtbl->GetBufferSize(pb);
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1; pd.RTVFormats[0] = (DXGI_FORMAT)rt->dxgi; pd.SampleDesc.Count = 1;
        if (s_mg_pso) grave_defer((ID3D12Resource*)s_mg_pso);
        s_mg_pso = NULL;
        if (FAILED(dv->lpVtbl->CreateGraphicsPipelineState(dv, &pd, &IID_ID3D12PipelineState, (void**)&s_mg_pso))) {
            fprintf(stderr, "[FSR] merge pipeline failed%c", 10); s_mg_fail = 1; return 0; }
        s_mg_fmt = rt->dxgi;
        vb->lpVtbl->Release(vb); pb->lpVtbl->Release(pb);
    }
    const int mbl = (fsr_dbg_view() || reset) ? 0 : fsr_mblur();   /* cuts / frame gaps: last frame's motion is not valid */
    const int vmk_ok = mbl && s_fsr_vmk && s_fsr_vmk_fr == s_fsr_frame_r + 1u && s_fsr_vmk_w == s_fsr_cw && s_fsr_vmk_h == s_fsr_ch;
    D3D12_CPU_DESCRIPTOR_HANDLE ch; s_mg_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_mg_heap, &ch);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.Format = (DXGI_FORMAT)rt->dxgi; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    dv->lpVtbl->CreateShaderResourceView(dv, s_fsr_out, &sv, ch);
    {   /* t1/t2: motion + depth inputs (RSX_DLSS_DEBUG) */
        const UINT inc = dv->lpVtbl->GetDescriptorHandleIncrementSize(dv, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_SHADER_RESOURCE_VIEW_DESC s2 = sv;
        s2.Format = DXGI_FORMAT_R16G16_FLOAT; ch.ptr += inc;
        dv->lpVtbl->CreateShaderResourceView(dv, s_fsr_mv, &s2, ch);
        s2.Format = DXGI_FORMAT_R32_FLOAT; ch.ptr += inc;
        dv->lpVtbl->CreateShaderResourceView(dv, s_fsr_z, &s2, ch);
        s2.Format = DXGI_FORMAT_R8_UNORM; ch.ptr += inc;   /* t3: PORT_MBLUR weapon mask, a null view without one */
        dv->lpVtbl->CreateShaderResourceView(dv, vmk_ok ? s_fsr_vmk : NULL, &s2, ch);
    }
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    fsr_barrier(s_fsr_out, &s_fsr_out_st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (vmk_ok) fsr_barrier(s_fsr_vmk, &s_fsr_vmk_st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (fsr_dbg_view() || mbl) {
        const D3D12_RESOURCE_STATES rd2 = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        fsr_barrier(s_fsr_mv, &s_fsr_mv_st, rd2);
        fsr_barrier(s_fsr_z, &s_fsr_z_st, rd2);
    }
    off_rt_transition(slot, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = off_rt_rtv(slot);
    cl->lpVtbl->OMSetRenderTargets(cl, 1, &rh, FALSE, NULL);
    D3D12_VIEWPORT vp = {0, 0, (float)s_fsr_cw, (float)s_fsr_ch, 0.0f, 1.0f};
    D3D12_RECT sc = {0, 0, (LONG)s_fsr_cw, (LONG)s_fsr_ch};
    cl->lpVtbl->RSSetViewports(cl, 1, &vp); cl->lpVtbl->RSSetScissorRects(cl, 1, &sc);
    ID3D12DescriptorHeap* hh[] = { s_mg_heap };
    cl->lpVtbl->SetDescriptorHeaps(cl, 1, hh);
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_mg_rs);
    cl->lpVtbl->SetPipelineState(cl, s_mg_pso);
    D3D12_GPU_DESCRIPTOR_HANDLE gh; s_mg_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_mg_heap, &gh);
    cl->lpVtbl->SetGraphicsRootDescriptorTable(cl, 0, gh);
    {   const float uf = (s_fsr_up_r > 0.0f && s_fsr_up_r < 1.0f) ? s_fsr_up_r : 1.0f;
        const float k[4] = { (float)fsr_dbg_view(), uf, mbl ? (vmk_ok ? 1.0f : 0.0f) : fsr_dbg_scale(), (float)mbl * 0.01f };
        cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, 1, 4, k, 0); }
    cl->lpVtbl->DrawInstanced(cl, 3, 1, 0, 0);
    vp_set_heaps(cl);   /* + the guest sampler heap (Phase 2) */
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_d3d.vp_root_sig);
    if (s_gf_buf)
        cl->lpVtbl->SetGraphicsRootShaderResourceView(cl, 3, s_gf_buf->lpVtbl->GetGPUVirtualAddress(s_gf_buf) + (u64)T_PARITY * GF_CAP);
    off_rt_transition(slot, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return 1;
}
/* v184: F12 capture -> fsr_mv.raw (R16G16F) + fsr_z.raw (R32F). */
void fsr_cap_dump(const char* dir, u32 fi, u32 nd)
{
    char path[512];
    if (s_fsr_mv) { snprintf(path, sizeof path, "%s/fsr_mv.raw", dir);
        cap_readback_write(s_fsr_mv, s_fsr_cw, s_fsr_ch, DXGI_FORMAT_R16G16_FLOAT, s_fsr_mv_st, fi, path); }
    if (s_fsr_z) { snprintf(path, sizeof path, "%s/fsr_z.raw", dir);
        cap_readback_write(s_fsr_z, s_fsr_cw, s_fsr_ch, DXGI_FORMAT_R32_FLOAT, s_fsr_z_st, fi, path); }
    if (s_fsr_rx) { snprintf(path, sizeof path, "%s/fsr_rx.raw", dir);
        cap_readback_write(s_fsr_rx, s_fsr_cw, s_fsr_ch, DXGI_FORMAT_R8_UNORM, s_fsr_rx_st, fi, path); }
    snprintf(path, sizeof path, "%s/fsr_draws.txt", dir);
    FILE* f = fopen(path, "w");
    if (f) {
        fprintf(f, "# d mt(0 none,1 exact,2 exact-instance,3 nearest,4 camera-split,5 ambiguous nearest,6 re-matched,7 view-locked,8 loose) chain bd slot pslot fp vs tex0 tex1 count\n");
        for (u32 d = 0; d < nd && d < MAX_DRAWS; d++) {
            const D3D12DrawRecord* dr = &T_DRAWS[d];
            if (dr->fsr != 1) continue;
            fprintf(f, "%u %u %u %g %u %d %08X %d %08X %08X %u\n", d, dr->fsr_mt, dr->fsr_chain, dr->fsr_bd, dr->fsr_slot,
                    (int)dr->fsr_pslot, dr->fp_addr, dr->vs_idx, (u32)dr->tex[0].raw, (u32)dr->tex[1].raw, dr->ib_count ? dr->ib_count : dr->vertex_count);
        }
        fclose(f);
    }
    fprintf(stderr, "[FSR] capture: motion/depth dumped (Home mode %d)%c", s_fsr_ab, 10);
}
/* RSX_MV_DUMP=<K> (2..64; unset / 0 = off): offline motion-vector quality dumps (tools/fgq_r1.py), the R2/R3 keys:
 * Pause (RSX_MV_DUMP_KEY=<Windows VK code>), RSX_MV_DUMP_AFTER=<s> (once, s seconds after the first scene),
 * RSX_MV_DUMP_AUTO=<s> (every s seconds of play, up to 6 bursts) or a file logs\mvdump.now (checked once a second,
 * renamed mvdump.done) arm a burst of K consecutive scene frames. Each stores what the upscaler / frame generation were
 * handed -- colour, depth r32f, motion vectors rg16f (UV, previous - current) -- plus the motion pass's depth before
 * the camera fill, whose value is the pixel's source (4 no draw, -1-z no match, -3-z ambiguous, 0..1 matched):
 * <RSX_MV_DUMP_DIR, default logs\mvdump>\burstNN\fNN_{col,z,zpre,mv}.raw (16-byte header: w h pitch dxgi, rows padded
 * to 256 bytes) and a JSON line per frame in frames.jsonl (camera matrix the fill used, jitter, sizes). Copies ride
 * the frame's command list; the readback at present waits for the GPU (a short stall per dumped frame only). */
typedef struct { ID3D12Resource* r; D3D12_RESOURCE_STATES st; u32 w, h, f; } MvdTex;
static MvdTex s_mvd_t[4];   /* render thread: colour, depth, depth before the fill, motion */
static const char* const s_mvd_nm[4] = { "col", "z", "zpre", "mv" };
static int s_mvd_k = -1, s_mvd_key = 0x13, s_mvd_left, s_mvd_idx, s_mvd_auto_n, s_mvd_have, s_mvd_keywas;
static double s_mvd_after = -1.0, s_mvd_auto = 0.0;
static u32 s_mvd_burst;
static ULONGLONG s_mvd_t0, s_mvd_tauto, s_mvd_tchk;
static char s_mvd_meta[8192];
static char s_mvd_dir[260] = "logs\\mvdump";
static int fsr_mvd_on(void)
{
    if (s_mvd_k < 0) {
        const char* e = getenv("RSX_MV_DUMP");
        s_mvd_k = (e && *e && atoi(e) > 0) ? (atoi(e) < 2 ? 2 : atoi(e) > 64 ? 64 : atoi(e)) : 0;
        if ((e = getenv("RSX_MV_DUMP_KEY")) && *e) s_mvd_key = (int)strtol(e, NULL, 0);
        if ((e = getenv("RSX_MV_DUMP_AFTER")) && *e) s_mvd_after = atof(e);
        if ((e = getenv("RSX_MV_DUMP_AUTO")) && *e) s_mvd_auto = atof(e);
        if ((e = getenv("RSX_MV_DUMP_DIR")) && *e) snprintf(s_mvd_dir, sizeof s_mvd_dir, "%s", e);
        if (s_mvd_k) fprintf(stderr, "[mvdump] RSX_MV_DUMP=%d: key 0x%X / logs\\mvdump.now%s%s arm a burst of %d scene frames -> %s%c", s_mvd_k, s_mvd_key,
                             s_mvd_after >= 0.0 ? ", once after RSX_MV_DUMP_AFTER s" : "", s_mvd_auto > 0.0 ? ", every RSX_MV_DUMP_AUTO s" : "", s_mvd_k, s_mvd_dir, 10);
    }
    return s_mvd_k > 0;
}
static void fsr_mvd_arm(const char* why)
{
    if (s_mvd_left) return;
    s_mvd_left = s_mvd_k; s_mvd_idx = 0; s_mvd_burst++;
    char d[300]; CreateDirectoryA(s_mvd_dir, NULL);
    snprintf(d, sizeof d, "%s\\burst%02u", s_mvd_dir, s_mvd_burst); CreateDirectoryA(d, NULL);
    fprintf(stderr, "[mvdump] burst %u armed (%s): next %d scene frames%c", s_mvd_burst, why, s_mvd_k, 10);
}
/* fsr_dispatch: 1 = dump this scene frame */
static int fsr_mvd_frame(void)
{
    if (!fsr_mvd_on()) return 0;
    if (!s_mvd_t0) { s_mvd_t0 = s_mvd_tauto = GetTickCount64(); }
    const ULONGLONG now = GetTickCount64();
    if (s_mvd_after >= 0.0 && now - s_mvd_t0 >= (ULONGLONG)(s_mvd_after * 1000.0)) { s_mvd_after = -1.0; fsr_mvd_arm("RSX_MV_DUMP_AFTER"); }
    if (s_mvd_auto > 0.0 && s_mvd_auto_n < 6 && now - s_mvd_tauto >= (ULONGLONG)(s_mvd_auto * 1000.0)) {
        s_mvd_tauto = now; s_mvd_auto_n++; fsr_mvd_arm("RSX_MV_DUMP_AUTO"); }
    return s_mvd_left > 0 && !s_mvd_have;
}
/* copy src (its state tracked in *st) into dump texture i; both end in COPY_SOURCE */
static void fsr_mvd_copy(int i, ID3D12Resource* src, D3D12_RESOURCE_STATES* st)
{
    if (!src) return;
    MvdTex* t = &s_mvd_t[i];
    D3D12_RESOURCE_DESC d; src->lpVtbl->GetDesc(src, &d);
    if (t->r && (t->w != (u32)d.Width || t->h != d.Height || t->f != (u32)d.Format)) { grave_defer(t->r); t->r = NULL; }
    if (!t->r) {
        t->r = fsr_tex((u32)d.Width, d.Height, d.Format, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, NULL);
        if (!t->r) return;
        t->st = D3D12_RESOURCE_STATE_COPY_DEST; t->w = (u32)d.Width; t->h = d.Height; t->f = (u32)d.Format;
    }
    fsr_barrier(src, st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    fsr_barrier(t->r, &t->st, D3D12_RESOURCE_STATE_COPY_DEST);
    s_d3d.cmd_list->lpVtbl->CopyResource(s_d3d.cmd_list, t->r, src);
    fsr_barrier(t->r, &t->st, D3D12_RESOURCE_STATE_COPY_SOURCE);
}
/* render_frame_impl, every presented frame: triggers, and the readback of a dumped frame */
static void fsr_mvd_present(u32 fi)
{
    if (!fsr_mvd_on()) return;
    { const int dn = (GetAsyncKeyState(s_mvd_key) & 0x8000) != 0;
      if (dn && !s_mvd_keywas) fsr_mvd_arm("key");
      s_mvd_keywas = dn; }
    { const ULONGLONG now = GetTickCount64();
      if (now - s_mvd_tchk > 1000) { s_mvd_tchk = now;
          if (GetFileAttributesA("logs\\mvdump.now") != INVALID_FILE_ATTRIBUTES) {
              MoveFileExA("logs\\mvdump.now", "logs\\mvdump.done", MOVEFILE_REPLACE_EXISTING); fsr_mvd_arm("logs\\mvdump.now"); } } }
    if (!s_mvd_have) return;
    s_mvd_have = 0;
    char path[400];
    for (int i = 0; i < 4; i++) {
        if (!s_mvd_t[i].r) continue;
        snprintf(path, sizeof path, "%s\\burst%02u\\f%02d_%s.raw", s_mvd_dir, s_mvd_burst, s_mvd_idx, s_mvd_nm[i]);
        cap_readback_write(s_mvd_t[i].r, s_mvd_t[i].w, s_mvd_t[i].h, s_mvd_t[i].f, D3D12_RESOURCE_STATE_COPY_SOURCE, fi, path);
    }
    snprintf(path, sizeof path, "%s\\burst%02u\\frames.jsonl", s_mvd_dir, s_mvd_burst);
    FILE* f = fopen(path, "a");
    if (f) { fprintf(f, "{\"f\": %d, %s}\n", s_mvd_idx, s_mvd_meta); fclose(f); }
    s_mvd_idx++;
    if (--s_mvd_left <= 0) { s_mvd_left = 0; fprintf(stderr, "[mvdump] burst %u written: %d frames in %s\\burst%02u%c", s_mvd_burst, s_mvd_idx, s_mvd_dir, s_mvd_burst, 10); }
}
/* ---- RFOM_DLSS_CAM: camera solve (render thread) and the camera fill ---- */
static ID3D12RootSignature* s_cf_rs; static ID3D12PipelineState* s_cf_pso; static ID3D12DescriptorHeap* s_cf_heap;
static UINT s_cf_inc; static u32 s_cf_ring; static int s_cf_fail;
static rfom_fgcam_decay_t s_cf_decay = { { 0 }, -1 };   /* RFOM_CAM_FILL_DECAY */
static u32 s_cf_st[4], s_cf_cut, s_cf_dep[2], s_cf_plur, s_cf_med, s_cf_held, s_cf_loose, s_cf_run[4], s_cf_faded;   /* per frame: exact / fallback (no agreement) / none (no candidates) / no record data; cuts; fill with / without scene depth */
static u32 s_cf_cand, s_cf_elig, s_cf_tried, s_cf_bad, s_cf_mt[5];
static u32 s_cf_fgr[2];   /* RFOM_DLSS_FG_CAM_RESET: frame generation resets on held / unsolved (or plurality) frames */
static const char s_cf_hlsl[] =
"Texture2D<float> dep : register(t0);\n"
"RWTexture2D<float2> mvo : register(u0);\n"
"RWTexture2D<float> zo : register(u1);\n"
"cbuffer K : register(b0) { float4 m0, m1, m2, m3; float4 j; uint4 f; float4 g; };\n"   /* j = jitter ndc xy, render w h; f = has depth, has M, rw, rh; g.x = zero-motion depth floor */
"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {\n"
"    if (id.x >= f.z || id.y >= f.w) return;\n"
"    float z = zo[id.xy];\n"
"    float d = 1.0;\n"
"    if (z == 4.0) d = f.x ? dep[id.xy] : 1.0;\n"      /* no draw wrote here: the scene's depth */
"    else if (z <= -0.5 && z > -2.5) d = saturate(-1.0 - z);\n"     /* a draw with no previous-frame match: its depth */
"    else if (z <= -2.5 && z > -4.5) { d = saturate(-3.0 - z); if (!f.y) { zo[id.xy] = d; return; } }\n"   /* ambiguous match: its own motion unless there is a camera */
"    else if (!(z >= 0.0 && z <= 1.0)) { zo[id.xy] = saturate(z); return; }\n"   /* never hand the upscaler / FG a depth outside 0..1 */
"    else if (f.y && z >= g.x && all(mvo[id.xy] == float2(0, 0))) d = z;\n"   /* matched, exactly zero motion, far: camera motion (see RSX_DLSS_MV_ZEROFIX) */
"    else return;\n"
"    zo[id.xy] = d;\n"
"    float2 mv = float2(0, 0);\n"
"    if (f.y) {\n"
"        float2 n = float2((id.x + 0.5) / j.z * 2.0 - 1.0, 1.0 - (id.y + 0.5) / j.w * 2.0) - j.xy;\n"   /* un-jittered ndc */
"        float4 c = float4(n, d, 1.0);\n"
"        float4 p = float4(dot(m0, c), dot(m1, c), dot(m2, c), dot(m3, c));\n"
"        if (p.w > 1e-6) mv = (p.xy / p.w - n) * float2(0.5, -0.5);\n"   /* as the motion PS: previous minus current, UV units */
"    }\n"
"    mvo[id.xy] = mv;\n"
"}\n";
static int cf_init(void)
{
    if (s_cf_pso) return 1;
    if (s_cf_fail) return 0;
    s_cf_fail = 1;
    D3D12_DESCRIPTOR_RANGE rg[2]; memset(rg, 0, sizeof rg);
    rg[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg[0].NumDescriptors = 1; rg[0].BaseShaderRegister = 0; rg[0].OffsetInDescriptorsFromTableStart = 0;
    rg[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; rg[1].NumDescriptors = 2; rg[1].BaseShaderRegister = 0; rg[1].OffsetInDescriptorsFromTableStart = 1;
    D3D12_ROOT_PARAMETER rp[2]; memset(rp, 0, sizeof rp);
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[0].Constants.ShaderRegister = 0; rp[0].Constants.Num32BitValues = 28;
    rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[1].DescriptorTable.NumDescriptorRanges = 2; rp[1].DescriptorTable.pDescriptorRanges = rg;
    rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rd = {0}; rd.NumParameters = 2; rd.pParameters = rp;
    ID3DBlob *sig = NULL, *err = NULL, *cs = NULL;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err))) { if (err) err->lpVtbl->Release(err); return 0; }
    HRESULT hr = s_d3d.device->lpVtbl->CreateRootSignature(s_d3d.device, 0, sig->lpVtbl->GetBufferPointer(sig), sig->lpVtbl->GetBufferSize(sig),
                                                           &IID_ID3D12RootSignature, (void**)&s_cf_rs);
    sig->lpVtbl->Release(sig);
    if (FAILED(hr)) { s_cf_rs = NULL; return 0; }
    if (FAILED(shc_compile(s_cf_hlsl, sizeof s_cf_hlsl - 1, "dlss_cam_fill", "main", "cs_5_0", &cs, &err)) || !cs) {
        fprintf(stderr, "[DLSS] camera fill shader: %s -- camera fill off%c", err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?", 10);
        if (err) err->lpVtbl->Release(err);
        return 0;
    }
    if (err) err->lpVtbl->Release(err);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd; memset(&pd, 0, sizeof pd);
    pd.pRootSignature = s_cf_rs;
    pd.CS.pShaderBytecode = cs->lpVtbl->GetBufferPointer(cs); pd.CS.BytecodeLength = cs->lpVtbl->GetBufferSize(cs);
    hr = s_d3d.device->lpVtbl->CreateComputePipelineState(s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&s_cf_pso);
    cs->lpVtbl->Release(cs);
    if (FAILED(hr)) { s_cf_pso = NULL; return 0; }
    D3D12_DESCRIPTOR_HEAP_DESC hd = {0}; hd.NumDescriptors = 3u * FSR_RING; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(s_d3d.device->lpVtbl->CreateDescriptorHeap(s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_cf_heap))) {
        s_cf_heap = NULL; s_cf_pso->lpVtbl->Release(s_cf_pso); s_cf_pso = NULL; return 0; }
    s_cf_inc = s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    s_cf_fail = 0;
    return 1;
}
/* This frame's camera M from the record side's candidates. Returns 1 exact,
 * 2 fallback (candidates disagree), 0 none (no candidates: a still camera or no
 * static instance seen), 3 no record data. */
static int cam_solve_core(u32 fr, u32 n, double (*Ms)[16], const u32* pg, double M[16], int* cut);
static u32 s_cf_rskip, s_cf_rout;   /* RFOM_DLSS_CAM_REP: candidates left out / programs left out (camera/600) */
static float s_cf_dsp = -1.0f, s_cf_dmo = -1.0f;   /* RFOM_FG_DIAG: medoid spread / motion of the last solve (-1 = n/a) */
/* RSX_MV_DUMP: how the last solve decided (v vote, l loose vote, m medoid, p plurality, u unsolved) and its candidates */
static char s_cf_path = '-';
static u32 s_cf_dn, s_cf_dprog[CAM_MAX]; static u8 s_cf_dprobe[CAM_MAX]; static double s_cf_dM[CAM_MAX][16];
static int cam_solve(u32 fr, double M[16], float j[2], int* cut)
{
    dlss_cam_midz_init();
    *cut = 0;
    s_cf_dsp = s_cf_dmo = -1.0f; s_cf_path = '-'; s_cf_dn = 0;
    const CamFrame* cf = &s_cam[fr % FSR_RING];
    if (cf->tag != fr) return 3;
    MemoryBarrier();
    u32 n = cf->n; if (n > CAM_MAX) n = CAM_MAX;
    static double Ms[CAM_MAX][16], Mv[CAM_MAX][16];
    u32 pg[CAM_MAX], pv[CAM_MAX]; u8 pr[CAM_MAX];
    memcpy(Ms, (const void*)cf->M, n * sizeof Ms[0]);
    memcpy(pg, (const void*)cf->prog, n * sizeof pg[0]);
    memcpy(pr, (const void*)cf->probe, n * sizeof pr[0]);
    j[0] = cf->jnx; j[1] = cf->jny;
    const u32 el = cf->elig, tr = cf->tried, bd = cf->bad, rs = cf->rskip; u32 mt[5]; memcpy(mt, cf->mt, sizeof mt);
    MemoryBarrier();
    if (cf->tag != fr) return 3;
    s_cf_cand += n; s_cf_elig += el; s_cf_tried += tr; s_cf_bad += bd; s_cf_rskip += rs;
    for (int k = 0; k < 5; k++) s_cf_mt[k] += mt[k];
    if (!n) return 0;
    s_cf_dn = n; memcpy(s_cf_dM, Ms, n * sizeof Ms[0]); memcpy(s_cf_dprog, pg, n * sizeof pg[0]); memcpy(s_cf_dprobe, pr, n * sizeof pr[0]);
    /* RFOM_DLSS_CAM_REP: left-out programs' probes are scored below but never voted with */
    u32 nv = 0;
    for (u32 i = 0; i < n; i++) if (!pr[i]) { memcpy(Mv[nv], Ms[i], sizeof Ms[0]); pv[nv++] = pg[i]; }
    if (!nv) return 0;
    const int r = cam_solve_core(fr, nv, Mv, pv, M, cut);
    if (r == 1 && dlss_cam_rep()) {
        static const double I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        const double mo = vpcpu_mdist(M, I), good = dlss_cam_tol2() > dlss_cam_tol() ? dlss_cam_tol2() : dlss_cam_tol();
        static u32 nlog;
        for (u32 i = 0; i < n; i++) {
            CamRep* rp = cam_rep(pg[i]);
            if (rp->hash != pg[i]) { rp->r.score = 0; rp->r.out = 0; rp->hash = pg[i]; }
            const double d = vpcpu_mdist(M, Ms[i]);
            const int ch = rfom_camrep_step(&rp->r, d, mo, good);
            if (ch > 0) s_cf_rout++;
            if (ch && (nlog < 16 || nlog % 200 == 0))
                fprintf(stderr, "[DLSS] camera candidates from program %08X %s (%.2g ndc from the solved camera, motion %.2g; RFOM_DLSS_CAM_REP)%c",
                        pg[i], ch > 0 ? "left out: they keep disagreeing" : "taken again", d > 1e8 ? -1.0 : d, mo, 10);
            if (ch) nlog++;
        }
    }
    return r;
}
static int cam_solve_core(u32 fr, u32 n, double (*Ms)[16], const u32* pg, double M[16], int* cut)
{
    int agree = 0;
    const double tol = dlss_cam_tol();
    const int b = vpcpu_vote((const double (*)[16])Ms, (int)n, tol, &agree);
    if (b < 0) {
        /* Why the candidates disagree (first 16 fallbacks; every 600th after that): the
         * group sizes and each candidate's distance to the largest group's matrix. */
        int cnt[CAM_MAX], g = -1, gc = 0, uniq = 1;
        for (u32 i = 0; i < n; i++) {
            cnt[i] = 0;
            for (u32 k = 0; k < n; k++) if (i == k || vpcpu_mdist(Ms[i], Ms[k]) <= tol) cnt[i]++;
            if (cnt[i] > gc) { gc = cnt[i]; g = (int)i; }
        }
        for (u32 i = 0; i < n && g >= 0; i++)
            if (cnt[i] == gc && vpcpu_mdist(Ms[g], Ms[i]) > tol) uniq = 0;
        static u32 nlog;
        if (g >= 0 && (nlog < 16 || (nlog % 600 == 0 && port_stats_log()))) {
            char line[1024]; int o = snprintf(line, sizeof line, "[DLSS] camera candidates disagree (frame %u, %u candidates, largest group %d%s):",
                                              fr, n, gc, uniq ? "" : ", tied");
            for (u32 i = 0; i < n && o > 0 && o < (int)sizeof line - 48; i++) {
                const double d = vpcpu_mdist(Ms[g], Ms[i]);
                o += snprintf(line + o, sizeof line - (size_t)o, " %08X/%d/%.2g", pg[i], cnt[i], d > 1e8 ? -1.0 : d);
            }
            fprintf(stderr, "%s (program/group/ndc to the largest group, -1 = behind)%c", line, 10);
        }
        nlog++;
        /* RFOM_DLSS_CAM_PLURALITY=1: take a unique largest group of 2+ instead of no
         * camera motion; no cut test on it. */
        if (!dlss_cam_plur() || g < 0 || gc < 2 || !uniq) {
            const double tol2 = dlss_cam_tol2();
            if (tol2 > tol) {
                int a2 = 0;
                const int b2 = vpcpu_vote_majority((const double (*)[16])Ms, (int)n, tol2, 3, &a2);
                if (b2 >= 0) {
                    memcpy(M, Ms[b2], sizeof Ms[0]); s_cf_loose++; s_cf_path = 'l';
                    if (dlss_cut_on() && vpcpu_is_cut(M, 1.0)) *cut = 1;
                    return 1;
                }
            }
            double sp = 0.0, mo = 0.0;
            if (dlss_cam_med()) {
                const double rel = dlss_cam_med_rel();
                const int m = vpcpu_medoid((const double (*)[16])Ms, (int)n, rel > 0.0 ? 0.05 : 0.02, rel > 0.0 ? rel : 1.0 / 3.0, &sp, &mo);
                s_cf_dsp = (float)sp; s_cf_dmo = mo > 1e8 ? -1.0f : (float)mo;
                if (m >= 0) {
                    memcpy(M, Ms[m], sizeof Ms[0]); s_cf_med++; s_cf_path = 'm';
                    if (rel > 0.0 && dlss_cut_on() && vpcpu_is_cut(M, 1.0)) *cut = 1;
                    return 1;
                }
            }
            /* Still unsolved after the loose vote and the medoid (first 24; every 200th after): each candidate's
             * own motion (ndc vs "no camera motion"), so a second camera (near-zero motion: weapon / UI / scope)
             * can be told from spread that grows with the motion (shake / recoil). */
            static u32 ulog;
            if (port_stats_log() && (ulog < 24 || ulog % 200 == 0)) {   /* PORT_STATS_LOG=1 / PORT_DIAG=1 */
                static const double I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
                char line[1024]; int o = snprintf(line, sizeof line, "[DLSS] camera unsolved (frame %u, %u candidates, medoid spread %.3g motion %.3g):",
                                                  fr, n, sp, mo > 1e8 ? -1.0 : mo);
                for (u32 i = 0; i < n && o > 0 && o < (int)sizeof line - 40; i++) {
                    const double d = vpcpu_mdist(Ms[i], I);
                    o += snprintf(line + o, sizeof line - (size_t)o, " %08X/%.2g", pg[i], d > 1e8 ? -1.0 : d);
                }
                fprintf(stderr, "%s (program/motion ndc, -1 = behind)%c", line, 10);
            }
            ulog++;
            s_cf_path = 'u';
            return 2;
        }
        memcpy(M, Ms[g], sizeof Ms[0]);
        s_cf_plur++; s_cf_path = 'p';
        return 1;
    }
    memcpy(M, Ms[b], sizeof Ms[0]); s_cf_path = 'v';
    if (dlss_cut_on() && vpcpu_is_cut(M, 1.0)) *cut = 1;
    return 1;
}
/* RFOM_DLSS_FG_CAM_RESET: how far camera M moves the screen in render pixels (1e9: a point behind the camera) */
static double fgc_px(const double* M, u32 rw, u32 rh)
{
    static const double I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const double d = vpcpu_mdist(M, I);
    return d > 1e8 ? 1e9 : d * 0.5 * (double)(rw > rh ? rw : rh);
}
/* RFOM_DLSS_FG_CAM_RESET (default 1; 0 = old, 2 = held cameras too): a frame whose camera was not solved
 * (rfom_fgcam_untrusted src) while the camera moves resets frame generation (DLSS-G / FSR 3 only; the upscaler
 * keeps its history), so it does not blend two views with a wrong or zero camera motion (double image while turning). */
static int fgc_reset(int src, double moving_px)
{
    static int mode = -1;
    if (mode < 0) mode = dlss_env_i("RFOM_DLSS_FG_CAM_RESET", 1, 0, 2);
    if (!(s_fg_ready || s_f3_ready) || !pfg_cam_reset(mode, src, moving_px)) return 0;
    s_cf_fgr[src == PFG_CAM_HELD ? 0 : 1]++;
    static int logged;
    if (!logged) {
        logged = 1;
        fprintf(stderr, "[FG] camera not solved this frame (%s) while the camera moves (%.1f px): frame generation reset (RFOM_DLSS_FG_CAM_RESET=%d)%c",
                src == PFG_CAM_HELD ? "last solved camera held" : "no camera motion / plurality guess", moving_px, mode, 10);
    }
    return 1;
}
/* Sentinel pixels of the motion / depth targets -> camera motion through the
 * scene depth (or zero motion, as before, when there is no exact M). */
static void cam_fill(u32 rw, u32 rh, float vw, float vh, const double* M, float jnx, float jny)
{
    if (!cf_init()) return;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const u32 w = s_fsr_cw, h = s_fsr_ch;
    ID3D12Resource* dres = NULL;
    const D3D12_RESOURCE_STATES dst = D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (s_cf_zi >= 0 && s_cf_zi < MAX_ZETA && s_zt[s_cf_zi].res && s_zt[s_cf_zi].off == s_cf_zoff) dres = s_zt[s_cf_zi].res;
    else if (s_cf_rti >= 0 && s_cf_rti < MAX_OFF_RTS && s_rtdepth[s_cf_rti]) dres = s_rtdepth[s_cf_rti];
    if (dres) {   /* the same pixel grid as the motion targets */
        D3D12_RESOURCE_DESC dd; dres->lpVtbl->GetDesc(dres, &dd);
        if (dd.Width != w || dd.Height != h) dres = NULL;
    }
    if (dres) { if (s_cf_zi >= 0 && dres == s_zt[s_cf_zi].res) zt_transition(s_cf_zi, dst); else rt_depth_transition(s_cf_rti, dst); }
    s_cf_dep[dres ? 0 : 1]++;
    fsr_barrier(s_fsr_mv, &s_fsr_mv_st, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    fsr_barrier(s_fsr_z, &s_fsr_z_st, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const u32 base = (s_cf_ring++ % FSR_RING) * 3u;
    D3D12_CPU_DESCRIPTOR_HANDLE ch; s_cf_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_cf_heap, &ch);
    D3D12_GPU_DESCRIPTOR_HANDLE gh; s_cf_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_cf_heap, &gh);
    ch.ptr += (SIZE_T)base * s_cf_inc; gh.ptr += (u64)base * s_cf_inc;
    { D3D12_SHADER_RESOURCE_VIEW_DESC sv; memset(&sv, 0, sizeof sv);
      sv.Format = dres ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT;
      sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      sv.Texture2D.MipLevels = 1;
      s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, dres, &sv, ch); }
    { D3D12_UNORDERED_ACCESS_VIEW_DESC uv; memset(&uv, 0, sizeof uv);
      uv.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      D3D12_CPU_DESCRIPTOR_HANDLE c1 = ch; c1.ptr += s_cf_inc;
      uv.Format = DXGI_FORMAT_R16G16_FLOAT; s_d3d.device->lpVtbl->CreateUnorderedAccessView(s_d3d.device, s_fsr_mv, NULL, &uv, c1);
      c1.ptr += s_cf_inc;
      uv.Format = DXGI_FORMAT_R32_FLOAT;    s_d3d.device->lpVtbl->CreateUnorderedAccessView(s_d3d.device, s_fsr_z, NULL, &uv, c1); }
    /* RSX_DLSS_MV_ZEROFIX (default 1): a matched draw whose previous constants equal its current ones
     * gets exactly zero motion. R1 world draws (floors, facades) do that while the camera turns -- the
     * view transform is not in their constants -- so they ghosted under FG (mvdump: 22-48% of the
     * bad pixels, all at depth >= 0.95). Such pixels at depth >= RSX_DLSS_MV_ZEROFIX_Z (default 0.5;
     * the weapon sits at ~0.18) take the camera motion instead. */
    static float zfz = -1.0f;
    if (zfz < 0.0f) {
        const int on = dlss_env_i("RSX_DLSS_MV_ZEROFIX", 1, 0, 1);
        const char* e = getenv("RSX_DLSS_MV_ZEROFIX_Z"); float t = e ? (float)atof(e) : 0.5f;
        if (!(t >= 0.0f && t <= 1.0f)) t = 0.5f;
        zfz = on ? t : 2.0f;
        fprintf(stderr, "[DLSS] zero-motion far draws: %s (z >= %.2f)%c", on ? "camera motion" : "kept (RSX_DLSS_MV_ZEROFIX=0)", t, 10);
    }
    u32 k[28]; memset(k, 0, sizeof k);
    if (M) for (int i = 0; i < 16; i++) { const float f = (float)M[i]; memcpy(&k[i], &f, 4); }
    { const float jj[4] = { jnx, jny, vw, vh }; memcpy(&k[16], jj, 16); }
    k[20] = dres ? 1u : 0u; k[21] = M ? 1u : 0u; k[22] = rw; k[23] = rh;
    memcpy(&k[24], &zfz, 4);
    cl->lpVtbl->SetDescriptorHeaps(cl, 1, &s_cf_heap);
    cl->lpVtbl->SetComputeRootSignature(cl, s_cf_rs);
    cl->lpVtbl->SetComputeRoot32BitConstants(cl, 0, 28, k, 0);
    cl->lpVtbl->SetComputeRootDescriptorTable(cl, 1, gh);
    cl->lpVtbl->SetPipelineState(cl, s_cf_pso);
    cl->lpVtbl->Dispatch(cl, (rw + 7u) / 8u, (rh + 7u) / 8u, 1u);
}
/* Run FSR on the finished scene surface and copy the result back over it. */
static void fsr_dispatch(void)
{
    s_rs_epoch++;
    r1l_collect(0);
    { static int hw = 0; const int hd = rsx_debug_keys() && (GetAsyncKeyState(VK_HOME) & 0x8000) != 0;   /* PORT_DEBUG_KEYS=1 */
      if (hd && !hw) {
          s_fsr_ab = (s_fsr_ab + 1) % 6;
          static const char* nm[6] = { "normal", "auto-exposure toggled", "no jitter", "FSR off (bypass)", "no jitter + no motion data", "draw-id debug (F12)" };
          fprintf(stderr, "[FSR] Home: mode %d = %s%c", s_fsr_ab, nm[s_fsr_ab], 10);
      }
      hw = hd;
      if (s_fsr_ctx && (s_fsr_ab == 1) != s_fsr_ab_ctx) { fsr_release(); s_fsr_done = 1; return; }   /* recreated next frame */
    }
    const int slot = s_fsr_slot;
    s_fsr_done = 1;
    if (slot < 0 || !fsr_live() || !s_fsr_mv_started) return;
    OffRT* rt = &s_d3d.off_rt[slot];
    const u32 w = SC(rt->w), h = SC(rt->h);
    if (w != s_fsr_cw || h != s_fsr_ch || !rt->res) return;
    mrt_diff_capture();   /* R1_MV_MRT=2: before the camera fill touches the real targets */
    s_cp_up_disp++;   /* R1_CREAM_PROBE */
    if (s_fsr_last_frame == 0 || s_fsr_frame_r != s_fsr_last_frame + 1u) s_cp_up_gap++;
    const int gtq = fsr_gt_begin(1);
    const float uf = (s_fsr_up_r > 0.0f && s_fsr_up_r < 1.0f) ? s_fsr_up_r : 1.0f;
    const u32 rw = uf < 1.0f ? (u32)((float)w * uf + 0.5f) : w, rh = uf < 1.0f ? (u32)((float)h * uf + 0.5f) : h;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const int mvd = fsr_mvd_frame();   /* RSX_MV_DUMP: the motion pass's depth before the fill (each pixel's source) */
    if (mvd) fsr_mvd_copy(2, s_fsr_z, &s_fsr_z_st);
    /* RFOM_DLSS_CAM: exact camera motion into the pixels no matched draw covered */
    int cam_cut = 0;
    double fg_M[16]; int fg_has_M = 0;   /* DLSS-G: the camera the fill used (none = no camera motion) */
    float fg_j[4] = { 0.0f, 0.0f, (float)w * uf, (float)h * uf };   /* its jitter (ndc) and view size (rsx_dlssg_ghost.inc) */
    static rfom_fgcam_hold_t hold;       /* RFOM_DLSS_FG_CAM_HOLD */
    static rfom_fgcam_latch_t fgc_latch; /* RFOM_DLSS_FG_CAM_RESET: the last solved camera's motion */
    int fg_cam = PFG_CAM_TRUSTED; double fg_cam_px = 0.0;
    if (!s_cf_armed) { hold.has = 0; s_fg_cam_still = 0; s_cf_decay.k = -1; }
    if (s_cf_armed) {
        double M[16]; float j[2] = { 0.0f, 0.0f };
        const u32 plur0 = s_cf_plur;
        const int cs = cam_solve(s_fsr_frame_r, M, j, &cam_cut);
        /* RFOM_DLSS_FG_CAM_HOLD (default 3, 0 = off): unsolved frames reuse the last solved camera for the
         * fill and DLSS-G alike (never across a frame gap or cut: those reset the history anyway). */
        static int hold_max = -1;
        if (hold_max < 0) { const char* e = getenv("RFOM_DLSS_FG_CAM_HOLD"); hold_max = (e && *e) ? atoi(e) : 3;
                            if (hold_max < 0) hold_max = 0; if (hold_max > 30) hold_max = 30;
                            fprintf(stderr, "[DLSS] unsolved camera: %s%c", hold_max ? "last solved camera held (RFOM_DLSS_FG_CAM_HOLD=0: none)"
                                                                                     : "no camera motion (RFOM_DLSS_FG_CAM_HOLD=0)", 10); }
        const int hgap = s_fsr_last_frame == 0 || s_fsr_frame_r != s_fsr_last_frame + 1u;
        const double* hM = rfom_fgcam_hold(&hold, cs == 1 ? M : NULL, hgap || (cs != 1 && cs != 2), cam_cut, hold_max);
        if (hM) { memcpy(fg_M, hM, sizeof fg_M); fg_has_M = 1;
                  /* RSX_DLSS_MV_REMATCH: the record thread's "where it was if it stayed put" (seqlock) */
                  InterlockedIncrement(&s_rm_mseq); memcpy(s_rm_M, hM, sizeof s_rm_M); s_rm_mframe = s_fsr_frame_r;
                  InterlockedIncrement(&s_rm_mseq); }
        if (cs == 2 && hM) s_cf_held++;
        { static const double I1[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };   /* RFOM_FG_HUD_LOST_PAUSE */
          s_fg_cam_still = cs == 1 && vpcpu_mdist(M, I1) < 1e-6 ? s_fg_cam_still + (s_fg_cam_still < 1000000) : 0; }
        fg_cam = rfom_fgcam_untrusted(&fgc_latch, s_fsr_frame_r, cs, hgap, cam_cut, s_cf_plur != plur0,
                                      cs == 1 ? fgc_px(M, rw, rh) : 0.0, cs == 2 && hM ? fgc_px(hM, rw, rh) : -1.0, &fg_cam_px);
        { static u32 run;   /* fallback streak lengths: why the hold (max hold_max frames) leaves frames uncovered */
          if (cs == 2) run++;
          else if (run) { s_cf_run[run <= 3 ? 0 : run <= 10 ? 1 : run <= 30 ? 2 : 3]++; run = 0; } }
        if (cs == 3) { float jx0, jy0; fsr_jitter(s_fsr_frame_r, uf, &jx0, &jy0);
                       j[0] = 2.0f * jx0 / ((float)w * uf); j[1] = -2.0f * jy0 / ((float)h * uf); }
        s_cf_st[cs]++;
        if (cam_cut) s_cf_cut++;
        if (s_fgd_on) {   /* RFOM_FG_DIAG: camera state of this frame; motion of the camera actually used */
            static const double I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
            s_fgdf.cam = cs == 1 ? 'S' : cs == 2 ? (hM ? 'H' : 'U') : cs == 0 ? 'N' : 'R';
            s_fgdf.sp = s_cf_dsp; s_fgdf.mo = s_cf_dmo;
            if (fg_has_M) { const double d = vpcpu_mdist(fg_M, I); s_fgdf.mo = d > 1e8 ? -1.0f : (float)d; }
        }
        { static int dec_on = -1;   /* RFOM_CAM_FILL_DECAY (rfom_fg_cam.h): the fill only, never fg_M */
          if (dec_on < 0) dec_on = rfom_fgcam_env(getenv("RFOM_CAM_FILL_DECAY"));
          double fM[16];
          const double* cf = rfom_fgcam_decay(&s_cf_decay, cam_cut ? NULL : hM, cs == 2 && !hgap && !cam_cut, dec_on, fM);
          if (cf) s_cf_faded++;
          cam_fill(rw, rh, (float)w * uf, (float)h * uf, fg_has_M ? fg_M : cf, j[0], j[1]); }
        fg_j[0] = j[0]; fg_j[1] = j[1];
    }
    const D3D12_RESOURCE_STATES rd = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    off_rt_transition(slot, rd);
    fsr_barrier(s_fsr_mv, &s_fsr_mv_st, rd);
    fsr_barrier(s_fsr_z, &s_fsr_z_st, rd);
    fsr_barrier(s_fsr_rx, &s_fsr_rx_st, rd);
    fsr_barrier(s_fsr_out, &s_fsr_out_st, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (mvd) {   /* RSX_MV_DUMP: what the upscaler / frame generation are handed */
        fsr_mvd_copy(0, rt->res, &rt->st); fsr_mvd_copy(1, s_fsr_z, &s_fsr_z_st); fsr_mvd_copy(3, s_fsr_mv, &s_fsr_mv_st);
        off_rt_transition(slot, rd); fsr_barrier(s_fsr_mv, &s_fsr_mv_st, rd); fsr_barrier(s_fsr_z, &s_fsr_z_st, rd);
        float jx = 0.0f, jy = 0.0f; fsr_jitter(s_fsr_frame_r, uf, &jx, &jy);
        int n = snprintf(s_mvd_meta, sizeof s_mvd_meta, "\"frame\": %u, \"w\": %u, \"h\": %u, \"rw\": %u, \"rh\": %u, \"col_dxgi\": %u, \"jit_px\": [%.6f, %.6f], "
                         "\"fill\": %d, \"fill_jit_ndc\": [%.8f, %.8f], \"cut\": %d, \"fg\": %d, \"t_ms\": %llu, \"M\": ",
                         s_fsr_frame_r, w, h, rw, rh, (u32)rt->dxgi, jx, jy, s_cf_armed, fg_j[0], fg_j[1], cam_cut, s_fg_on, (unsigned long long)GetTickCount64());
        if (fg_has_M) { n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "[");
                        for (int i = 0; i < 16 && n < (int)sizeof s_mvd_meta - 32; i++) n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "%s%.10g", i ? ", " : "", fg_M[i]);
                        n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "]"); }
        else n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "null");
        if (n > 0 && n < (int)sizeof s_mvd_meta) n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, ", \"cam_path\": \"%c\", \"cands\": [", s_cf_path);
        for (u32 c = 0; c < s_cf_dn && n > 0 && n < (int)sizeof s_mvd_meta - 420; c++) {
            n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "%s{\"prog\": \"%08X\", \"probe\": %d, \"M\": [", c ? ", " : "", s_cf_dprog[c], s_cf_dprobe[c]);
            for (int i = 0; i < 16; i++) n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "%s%.9g", i ? ", " : "", s_cf_dM[c][i]);
            n += snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "]}");
        }
        if (n > 0 && n < (int)sizeof s_mvd_meta - 2) snprintf(s_mvd_meta + n, sizeof s_mvd_meta - n, "]");
        s_mvd_have = 1;
    }

    struct ffxDispatchDescUpscale dd; memset(&dd, 0, sizeof dd);
    dd.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    dd.commandList = cl;
    dd.color  = fsr_res(rt->res, (DXGI_FORMAT)rt->dxgi, w, h, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dd.depth  = fsr_res(s_fsr_z, DXGI_FORMAT_R32_FLOAT, w, h, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dd.motionVectors = fsr_res(s_fsr_mv, DXGI_FORMAT_R16G16_FLOAT, w, h, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    if (fsr_rx_val() > 0.0f)
        dd.reactive = fsr_res(s_fsr_rx, DXGI_FORMAT_R8_UNORM, w, h, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    dd.output = fsr_res(s_fsr_out, (DXGI_FORMAT)rt->dxgi, w, h, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    float jx, jy; fsr_jitter(s_fsr_frame_r, uf, &jx, &jy);
    dd.jitterOffset.x = jx; dd.jitterOffset.y = jy;
    dd.motionVectorScale.x = (float)rw; dd.motionVectorScale.y = (float)rh;
    dd.renderSize.width = rw; dd.renderSize.height = rh;
    dd.upscaleSize.width = w; dd.upscaleSize.height = h;
    { static float sh = -1.0f; if (sh < 0.0f) { const char* e = getenv("RSX_FSR_SHARP"); sh = e ? (float)atof(e) : 0.25f;
                                                if (sh < 0.0f) sh = 0.0f; if (sh > 1.0f) sh = 1.0f; }
      dd.enableSharpening = sh > 0.0f; dd.sharpness = sh; }
    LARGE_INTEGER now, qf; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&qf);
    float dt = s_fsr_t_last.QuadPart ? (float)((double)(now.QuadPart - s_fsr_t_last.QuadPart) * 1000.0 / (double)qf.QuadPart) : 16.7f;
    s_fsr_t_last = now;
    const float dt_raw = dt;   /* PORT_DLSS_RESET_HITCH_MS needs the unclamped gap */
    if (dt < 1.0f) dt = 1.0f; if (dt > 100.0f) dt = 100.0f;
    dd.frameTimeDelta = dt;
    dd.preExposure = 1.0f;
    dd.reset = (s_fsr_last_frame == 0 || s_fsr_frame_r != s_fsr_last_frame + 1u) || cam_cut;   /* RFOM_DLSS_CUT: camera cut */
    unsigned fgd_why = 0;   /* RFOM_FG_DIAG: PORT_DLSS_RESET_* reasons */
    { /* PORT_DLSS_RESET_HITCH_MS (gap > N ms) / PORT_DLSS_RESET_CUTS (render or output size change); both 0 = unchanged */
      static int rq = -1; static pdq_reset_cfg rqc; static u32 prs[4]; static unsigned nlog; static uint32_t pgen;
      if (rq < 0) { rqc.cuts = pdq_env_int("PORT_DLSS_RESET_CUTS", 0); rqc.hitch_ms = pdq_env_float("PORT_DLSS_RESET_HITCH_MS", 0.0f);
                    rq = rqc.cuts || rqc.hitch_ms > 0.0f;
                    if (rq) fprintf(stderr, "[DLSS] extra history resets: cuts/resolution %s, hitch %s%.0f ms%c", rqc.cuts ? "on" : "off",
                                    rqc.hitch_ms > 0.0f ? "> " : "off ", rqc.hitch_ms > 0.0f ? rqc.hitch_ms : 0.0f, 10); }
      if (rq) {
          pdq_reset_in ri; memset(&ri, 0, sizeof ri);
          ri.raw_dt_ms = pdq_pause_gap(s_fsr_last_frame ? dt_raw : 0.0f, &pgen, (uint32_t)rsx_pause_gen);   /* gap spans a pause: not a hitch */
          ri.rw = rw; ri.rh = rh; ri.ow = w; ri.oh = h; ri.prw = prs[0]; ri.prh = prs[1]; ri.pow_ = prs[2]; ri.poh = prs[3];
          if (dynres_on() && prs[2] == w && prs[3] == h) { ri.prw = rw; ri.prh = rh; }   /* RSX_DYN_RES steps keep the history */
          const unsigned why = pdq_reset_reasons(&rqc, &ri);
          prs[0] = rw; prs[1] = rh; prs[2] = w; prs[3] = h;
          if (why && !dd.reset && nlog++ < 32)
              fprintf(stderr, "[DLSS] history reset:%s%s (frame gap %.0f ms, %ux%u -> %ux%u)%c", (why & PDQ_RESET_HITCH) ? " hitch" : "",
                      (why & PDQ_RESET_RESOLUTION) ? " resolution" : "", dt_raw, rw, rh, w, h, 10);
          if (why) dd.reset = true;
          fgd_why = why;
      } }
    if (s_fgd_on) {
        s_fgdf.scene = 1; s_fgdf.up = s_fsr_frame_r;
        s_fgdf.reset |= (u8)(((s_fsr_last_frame == 0 || s_fsr_frame_r != s_fsr_last_frame + 1u) ? FGD_R_GAP : 0) | (cam_cut ? FGD_R_CUT : 0) |
                             ((fgd_why & PDQ_RESET_HITCH) ? FGD_R_HITCH : 0) | ((fgd_why & PDQ_RESET_RESOLUTION) ? FGD_R_RES : 0));
    }
    /* RFOM_DLSS_FG_CAM_RESET: frame generation only; the upscaler keeps its history */
    const int fg_reset = dd.reset || (fg_cam != PFG_CAM_TRUSTED && fgc_reset(fg_cam, fg_cam_px));
    fsr_camera(&dd.cameraNear, &dd.cameraFar, &dd.cameraFovAngleVertical);
    dd.viewSpaceToMetersFactor = 1.0f;
    { const char* e = getenv("RSX_FSR_LINEAR"); dd.flags = (e && atoi(e)) ? 0u : FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB; }
    /* RSX_FSR_TEST=1: no FSR, scene -> out -> scene through the same path (plumbing check). */
    static int tst = -1; if (tst < 0) { const char* e = getenv("RSX_FSR_TEST"); tst = e ? atoi(e) : 0; }
    ffxReturnCode_t rc = FFX_API_RETURN_OK;
    if (tst || s_fsr_ab == 3) {
        off_rt_transition(slot, D3D12_RESOURCE_STATE_COPY_SOURCE);
        fsr_barrier(s_fsr_out, &s_fsr_out_st, D3D12_RESOURCE_STATE_COPY_DEST);
        cl->lpVtbl->CopyResource(cl, s_fsr_out, rt->res);
    } else if (s_dlss_on) {
        /* RSX_DYN_RES: the feature is made for the configured share and evaluates a smaller corner when the share drops */
        u32 frw = rw, frh = rh;
        if (dynres_on() && p_dlss_subrect && s_up_base > 0.0f) {
            const u32 bw = s_up_base < 1.0f ? (u32)((float)w * s_up_base + 0.5f) : w, bh = s_up_base < 1.0f ? (u32)((float)h * s_up_base + 0.5f) : h;
            if (bw >= rw && bh >= rh) { frw = bw; frh = bh; }
        } else if (dynres_on()) { static int said = 0; if (!said++) fprintf(stderr, "[dynres] rfom_dlss.dll has no rfom_dlss_subrect (old build): every step makes a new DLSS feature%c", 10); }
        if (s_dlss_on && (s_dlss_rw != frw || s_dlss_rh != frh)) s_dlss_need = 1;   /* render size changed: new feature */
        if (s_dlss_need) {
            const int pr = dlss_preset_once();
            s_dlss_need = 0;
            const int pre = s_dlss_pre_ok && s_dlss_pre[0] == frw && s_dlss_pre[1] == frh && s_dlss_pre[2] == w &&
                            s_dlss_pre[3] == h && s_dlss_pre[4] == (u32)pr;
            if (s_dlss_pre_ok) {
                if (!pre) fprintf(stderr, "[DLSS] pre-created feature %ux%u -> %ux%u does not match %ux%u -> %ux%u: creating a new one%c",
                                  s_dlss_pre[0], s_dlss_pre[1], s_dlss_pre[2], s_dlss_pre[3], frw, frh, w, h, 10);
                else fprintf(stderr, "[DLSS] using the pre-created feature (%ux%u -> %ux%u)%c", frw, frh, w, h, 10);
                s_dlss_pre_ok = 0;
            }
            if (s_dlss_rw) wait_for_gpu();   /* the old feature may still be in flight */
            s_dlss_rw = frw; s_dlss_rh = frh; s_dlss_sw = frw; s_dlss_sh = frh;   /* a new feature evaluates its full size */
            LARGE_INTEGER qa, qb; QueryPerformanceCounter(&qa);
            if (pre) { /* created and executed on the early-init thread */ }
            else if (!p_dlss_create(cl, frw, frh, w, h, 0, (unsigned)pr)) {
                fprintf(stderr, "[DLSS] feature creation failed -- switching to FSR 3.1%c", 10);
                s_dlss_bad = 1; s_dlss_on = 0; fsr_release();   /* fsr_ensure makes an FSR context next frame */
                rc = FFX_API_RETURN_ERROR;
            } else {
                QueryPerformanceCounter(&qb);
                fprintf(stderr, "[DLSS] feature creation on the render thread took %.0f ms%c",
                        (double)(qb.QuadPart - qa.QuadPart) * 1000.0 / (double)qf.QuadPart, 10);
                dlss_hist_save(frw, frh, w, h, (u32)pr);
            }
        }
        if (s_dlss_on && p_dlss_subrect && (s_dlss_sw != rw || s_dlss_sh != rh) && p_dlss_subrect(rw, rh)) { s_dlss_sw = rw; s_dlss_sh = rh; }
        if (s_dlss_on) {
            static float js = 0.0f; if (js == 0.0f) { const char* e = getenv("RSX_DLSS_JITTER_SIGN"); js = (e && atoi(e) < 0) ? -1.0f : 1.0f; }
            /* RFOM_DLSS_REACTIVE (default 1): hand DLSS the reactive mask the
             * motion pass writes for blended draws (smoke, fire, sparks, muzzle
             * flashes, glass; RSX_FSR_REACTIVE sets its value) as its "bias
             * current colour" mask, as FSR and XeSS already get it -- without
             * it DLSS treated particles as part of the surface behind them and
             * dragged them along that surface's motion (smearing, ghost trails).
             * 0 = the old evaluation without it. */
            static int rxd = -1;
            if (rxd < 0) { const char* e = getenv("RFOM_DLSS_REACTIVE"); rxd = e ? atoi(e) : 1;
                           rxd = pdq_env_int("PORT_DLSS_BIAS_MASK", rxd);   /* the cross-port switch, when set, wins */
                           fprintf(stderr, "[DLSS] reactive (bias current colour) mask: %s%c",
                                   !rxd ? "off (RFOM_DLSS_REACTIVE / PORT_DLSS_BIAS_MASK = 0)" : !p_dlss_eval2 ? "unavailable (old rfom_dlss.dll)" :
                                   fsr_rx_val() <= 0.0f ? "off (RSX_FSR_REACTIVE=0)" : "on", 10); }
            const int ok = (rxd && p_dlss_eval2 && s_fsr_rx && fsr_rx_val() > 0.0f)
                ? p_dlss_eval2(cl, rt->res, s_fsr_z, s_fsr_mv, s_fsr_out, js * jx, js * jy, (float)rw, (float)rh, dd.reset, dt, s_fsr_rx)
                : p_dlss_eval(cl, rt->res, s_fsr_z, s_fsr_mv, s_fsr_out, js * jx, js * jy, (float)rw, (float)rh, dd.reset, dt);
            if (!ok) rc = FFX_API_RETURN_ERROR;
            else fg_tag_scene(cl, s_fsr_z, (unsigned)s_fsr_z_st, s_fsr_mv, (unsigned)s_fsr_mv_st, rw, rh,
                              js * jx, js * jy, fg_reset, fg_has_M ? fg_M : NULL,
                              dd.cameraNear, dd.cameraFar, dd.cameraFovAngleVertical,   /* DLSS-G: the same depth / motion / jitter / camera */
                              (s_fsr_rx && fsr_rx_val() > 0.0f) ? s_fsr_rx : NULL, fg_j);
        }
    } else if (s_xess_on) {
#if RSX_HAVE_XESS
        if (s_xess_rw != rw || s_xess_rh != rh) {
            /* RSX_DYN_RES: inside the preset's input range only the motion-vector scale changes */
            if (dynres_on() && s_xess_rw && !s_xess_need && s_xess_q && xess_fits(s_xess_q, rw, rh, w, h)) {
                p_xessSetVelocityScale(s_xess_ctx, (float)rw, (float)rh);
                s_xess_rw = rw; s_xess_rh = rh;
            } else s_xess_need = 1;   /* render size changed: re-initialise */
        }
        if (s_xess_need) {
            s_xess_need = 0;
            if (s_xess_rw) wait_for_gpu();   /* the old setup may still be in flight */
            if (!xess_init(rw, rh, w, h)) {
                fprintf(stderr, "[XeSS] switching to FSR 3.1%c", 10);
                s_xess_bad = 1; s_xess_on = 0; fsr_release(); xess_release();   /* fsr_ensure makes an FSR context next frame */
                rc = FFX_API_RETURN_ERROR;
            }
        }
        if (s_xess_on) {
            xess_d3d12_execute_params_t xp; memset(&xp, 0, sizeof xp);
            xp.pColorTexture = rt->res;
            xp.pVelocityTexture = s_fsr_mv;
            xp.pDepthTexture = s_fsr_z;
            xp.pResponsivePixelMaskTexture = fsr_rx_val() > 0.0f ? s_fsr_rx : NULL;
            xp.pOutputTexture = s_fsr_out;
            xp.jitterOffsetX = jx; xp.jitterOffsetY = jy;
            xp.exposureScale = 1.0f;
            xp.resetHistory = dd.reset ? 1u : 0u;
            xp.inputWidth = rw; xp.inputHeight = rh;
            const xess_result_t xr = p_xessD3D12Execute(s_xess_ctx, cl, &xp);
            if (xr != XESS_RESULT_SUCCESS) {
                static int n = 0; if (n < 5 && ++n) fprintf(stderr, "[XeSS] execute failed (%d)%c", (int)xr, 10);
                rc = FFX_API_RETURN_ERROR;
                if (n >= 3) {   /* persistent: give up on XeSS */
                    fprintf(stderr, "[XeSS] switching to FSR 3.1%c", 10);
                    s_xess_bad = 1; fsr_release(); xess_release();
                }
            }
        }
#endif
    } else rc = p_ffxDispatch(&s_fsr_ctx, &dd.header);
    fsr_gt_end(gtq);
    if (rc == FFX_API_RETURN_OK && s_f3_ready) {   /* AMD FSR 3 frame generation: the same depth / motion / jitter / reset */
        ID3D12Resource *f3z = s_fsr_z, *f3mv = s_fsr_mv; unsigned f3zs = (unsigned)s_fsr_z_st, f3ms = (unsigned)s_fsr_mv_st;
        fgx_cfg();   /* RFOM_DLSS_FG_FX_MV / _STATS / _MV_DEBUG: the private copies (no motion zeroing: FSR 3 dispatches here) */
        if ((s_fgxc.fx || s_fgxc.stats || s_fgxc.mv_dbg) && f3zs == (unsigned)rd && f3ms == (unsigned)rd &&
            fgx_prep(cl, s_fsr_z, s_fsr_mv, (s_fsr_rx && fsr_rx_val() > 0.0f) ? s_fsr_rx : NULL, rw, rh, fg_has_M ? fg_M : NULL, fg_j)) {
            f3z = s_fgx.z; f3mv = s_fgx.mv; f3zs = f3ms = (unsigned)rd;
        }
        fgx_note_tag(fg_reset);
        f3_prepare(cl, f3z, f3zs, f3mv, f3ms, w, h, rw, rh, jx, jy, dt, fg_reset);
    }
    /* FFX bound its own descriptor heap / compute state. */
    vp_set_heaps(cl);   /* + the guest sampler heap (Phase 2) */
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_d3d.vp_root_sig);
    if (s_gf_buf)
        cl->lpVtbl->SetGraphicsRootShaderResourceView(cl, 3, s_gf_buf->lpVtbl->GetGPUVirtualAddress(s_gf_buf) + (u64)T_PARITY * GF_CAP);
    if (rc != FFX_API_RETURN_OK) {
        static int n = 0; if (n < 5 && ++n) fprintf(stderr, "[FSR] dispatch failed (%u)%c", (unsigned)rc, 10);
        return;
    }
    if (g_pc_photo_nohud) s_fgh.tagged = 1;   /* photo mode HUD hide: the HUD split needs the scene marked (any upscaler) */
    { static u32 nd = 0, nr = 0, gap = 0; nd++; if (dd.reset) { nr++; if (s_fsr_last_frame) gap += s_fsr_frame_r - s_fsr_last_frame; }
      if (nd % 600u == 0u) {
          const u32 rec = s_fsr_st_rec, mt = s_fsr_st_match, ov = s_fsr_st_over;
          static LARGE_INTEGER q0; static u64 t0; LARGE_INTEGER q1, qf; const u64 t1 = __rdtsc();
          QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&qf);
          const double tpms = (q0.QuadPart && t1 > t0 && q1.QuadPart > q0.QuadPart) ? (double)(t1 - t0) / ((double)(q1.QuadPart - q0.QuadPart) * 1000.0 / (double)qf.QuadPart) : 0.0;   /* TSC ticks per ms (0 on the first report) */
          q0 = q1; t0 = t1;
          if (port_stats_log()) fprintf(stderr, "[FSR] stats/600: history resets %u (frame gaps %u), scene draws %u, matched to last frame %.1f%%, over slot limit %u, lead waits %u, exact %.1f%%, camera fallback %.1f%%,                     ambiguous %.1f%% (view-attached kept %u, common camera term kept %u), depth-range draws %u, record %.3f ms/frame%c",
                  nr, gap, rec, rec ? 100.0 * mt / rec : 0.0, ov, s_fsr_st_wait, rec ? 100.0 * s_fsr_st_exact / rec : 0.0,
                                      rec ? 100.0 * s_fsr_st_cam / rec : 0.0, rec ? 100.0 * s_fsr_st_amb / rec : 0.0, s_fsr_st_vm, s_fsr_st_common, s_fsr_st_zr, tpms > 0.0 ? (double)s_fsr_st_tsc / tpms / 600.0 : 0.0, 10);
          if (s_gt_frames) { fprintf(stderr, "[FSR] GPU/frame (%u frames): motion pass %.3f ms, upscaler %.3f ms%c", s_gt_frames, s_gt_ms[0] / s_gt_frames, s_gt_ms[1] / s_gt_frames, 10);
                             s_gt_ms[0] = s_gt_ms[1] = 0.0; s_gt_frames = 0; }
          /* one line for the next play session: where the camera motion came from */
          { const u32 cf = s_cf_st[0] + s_cf_st[1] + s_cf_st[2] + s_cf_st[3];
            const u32 md = s_cf_mt[0] + s_cf_mt[1] + s_cf_mt[2] + s_cf_mt[3] + s_cf_mt[4];
            if (port_stats_log()) fprintf(stderr, "[DLSS] camera/600: %s | exact %u (plurality %u, loose vote %u, medoid %u), fallback %u (candidates disagree; last camera held %u, fill faded %u; streaks 1-3/4-10/11-30/31+ %u/%u/%u/%u), none %u (no candidates), no record %u, cuts->reset %u"
                            " | candidates %.1f/frame (exact-instance draws %.1f, evaluated %.1f, refused %.1f, left out %.1f; programs left out %u) | fill depth scene %u / none %u"
                            " | draws exact %.1f%% instance %.1f%% nearest %.1f%% camera-split %.1f%% unmatched %.1f%%"
                            " | render %ux%u of %ux%u (%.4f) | SSAO: %s%c",
                    !dlss_cam_exact() ? "RFOM_DLSS_CAM=fallback" : s_cf_armed ? "exact" : "exact (idle: debug / Home mode)",
                    s_cf_st[1], s_cf_plur, s_cf_loose, s_cf_med, s_cf_st[2], s_cf_held, s_cf_faded, s_cf_run[0], s_cf_run[1], s_cf_run[2], s_cf_run[3], s_cf_st[0], s_cf_st[3], s_cf_cut,
                    cf ? (double)s_cf_cand / cf : 0.0, cf ? (double)s_cf_elig / cf : 0.0, cf ? (double)s_cf_tried / cf : 0.0, cf ? (double)s_cf_bad / cf : 0.0, cf ? (double)s_cf_rskip / cf : 0.0, s_cf_rout,
                    s_cf_dep[0], s_cf_dep[1],
                    md ? 100.0 * s_cf_mt[1] / md : 0.0, md ? 100.0 * s_cf_mt[2] / md : 0.0, md ? 100.0 * s_cf_mt[3] / md : 0.0,
                    md ? 100.0 * s_cf_mt[4] / md : 0.0, md ? 100.0 * s_cf_mt[0] / md : 0.0, rw, rh, w, h, uf, ssao_status(), 10);
            if (port_stats_log() && s_cf_fgr[0] + s_cf_fgr[1])
                fprintf(stderr, "[DLSS] camera/600: frame generation reset on %u moving frames without a solved camera (RFOM_DLSS_FG_CAM_RESET): held %u, unsolved / plurality %u%c",
                        s_cf_fgr[0] + s_cf_fgr[1], s_cf_fgr[0], s_cf_fgr[1], 10);
            s_cf_fgr[0] = s_cf_fgr[1] = 0;
            memset(s_cf_st, 0, sizeof s_cf_st); memset(s_cf_mt, 0, sizeof s_cf_mt); memset(s_cf_dep, 0, sizeof s_cf_dep); memset(s_cf_run, 0, sizeof s_cf_run);
            s_cf_cut = s_cf_cand = s_cf_elig = s_cf_tried = s_cf_bad = s_cf_plur = s_cf_med = s_cf_held = s_cf_faded = s_cf_loose = s_cf_rskip = s_cf_rout = 0; }
          if (port_stats_log()) {   /* per-object motion: what was rescued, what still has only the camera's */
              volatile u32* m = s_mvr_st; const u32* s = s_mvs_st;
              fprintf(stderr, "[DLSS] object motion/600: re-matched %u (view-locked %u), loose identity %u (RSX_DLSS_MV_REMATCH/_VIEWLOCK/_LOOSE)"
                              " | not re-matched: unclear %u, no probe point %u, not evaluable %u, no reference %u, over budget %u, loose failed %u"
                              " | camera-only draws %u (split %u, fill %u): no key last frame %u, ambiguous dropped %u;"
                              " by program: rigid %u, skinned/morph %u, not evaluable %u, unknown %u; near the eye %u"
                              " | motion pass: replayed %u, blended->reactive %u, modulating %u, colour-off %u, depth-off %u, cut-out %u,"
                              " sub-viewport %u, fpkill %u, no PSO (compiling / vertex texture) %u, after the upscaler %u%c",
                      m[MVR_RM_OK] + m[MVR_RM_VL], m[MVR_RM_VL], m[MVR_LOOSE_OK],
                      m[MVR_RM_UNCLEAR], m[MVR_RM_NOPROBE], m[MVR_RM_NOEVAL], m[MVR_RM_NOREF], m[MVR_RM_BUDGET], m[MVR_LOOSE_FAIL],
                      m[MVR_CAM_SPLIT] + m[MVR_CAM_FILL], m[MVR_CAM_SPLIT], m[MVR_CAM_FILL], m[MVR_NOKEY], m[MVR_AMB_DROP],
                      m[MVR_CO_RIGID], m[MVR_CO_SKIN], m[MVR_CO_NOEVAL], m[MVR_CO_UNK], m[MVR_CO_NEAR],
                      s[MVS_DRAWN], s[MVS_BLEND_RX], s[MVS_MODUL], s[MVS_COLOUR_OFF], s[MVS_DEPTH_OFF], s[MVS_CUTOUT],
                      s[MVS_SUBVP], s[MVS_FPKILL], s[MVS_NOPSO], s[MVS_LATE], 10);
              volatile u32 (*n)[MVW_N] = s_mvn_st; volatile u32* wb = s_mvn_w;
              u32 na = 0, nl = 0;
              for (int i = 0; i < MVW_N; i++) { na += n[MVWS_AMBIG][i]; nl += n[MVWS_LOOSE][i]; }
              fprintf(stderr, "[DLSS] camera-only near the eye/600: ambiguous %u (over budget %u, unclear %u, no probe %u, not evaluable %u,"
                              " no reference %u, no candidates %u, re-match off %u) | material changed %u (loose: over budget %u, unclear %u,"
                              " no reference %u, other %u; no loose candidate %u, loose off %u) | other %u | over budget but near the eye: re-matched"
                              " anyway %u | view-attached keys found %u (keys probed %u) | no match but followed the view: still %u (moved with the world %u) | camera-only origin depth: behind %u, <0.5 %u, <1 %u, <2 %u, <5 %u, <20 %u, farther %u%c",
                      na, n[MVWS_AMBIG][MVW_BUDGET], n[MVWS_AMBIG][MVW_UNCLEAR], n[MVWS_AMBIG][MVW_NOPROBE], n[MVWS_AMBIG][MVW_NOEVAL],
                      n[MVWS_AMBIG][MVW_NOREF], n[MVWS_AMBIG][MVW_NOCAND], n[MVWS_AMBIG][MVW_OFF],
                      nl, n[MVWS_LOOSE][MVW_BUDGET], n[MVWS_LOOSE][MVW_UNCLEAR], n[MVWS_LOOSE][MVW_NOREF],
                      nl - n[MVWS_LOOSE][MVW_BUDGET] - n[MVWS_LOOSE][MVW_UNCLEAR] - n[MVWS_LOOSE][MVW_NOREF],
                      n[MVWS_NOLOOSE][MVW_NONE], n[MVWS_NOLOOSE][MVW_OFF], n[MVWS_OTHER][MVW_NONE], m[MVR_RM_NEARX],
                      m[MVR_KEY_NEAR], m[MVR_KEY_PROBE], m[MVR_VA_STILL], m[MVR_VA_WORLD],
                      wb[0], wb[1], wb[2], wb[3], wb[4], wb[5], wb[6], 10);
          }
          r1l_collect(1);
          for (int i = 0; i < MVR_N; i++) s_mvr_st[i] = 0;
          memset((void*)s_mvn_st, 0, sizeof s_mvn_st); memset((void*)s_mvn_w, 0, sizeof s_mvn_w);
          memset(s_mvs_st, 0, sizeof s_mvs_st);
          s_fsr_st_rec = s_fsr_st_match = s_fsr_st_over = s_fsr_st_wait = s_fsr_st_exact = s_fsr_st_cam = s_fsr_st_amb = s_fsr_st_vm = s_fsr_st_common = s_fsr_st_zr = 0; s_fsr_st_tsc = 0; nr = gap = 0;
      } }
    s_fsr_last_frame = s_fsr_frame_r;
    s_fsr_disp_frame = s_fsr_frame_r; s_fsr_disp_ms = GetTickCount64();
    if (!fsr_merge(slot, dd.reset ? 1 : 0)) {
        fsr_barrier(s_fsr_out, &s_fsr_out_st, D3D12_RESOURCE_STATE_COPY_SOURCE);
        off_rt_transition(slot, D3D12_RESOURCE_STATE_COPY_DEST);
        cl->lpVtbl->CopyResource(cl, rt->res, s_fsr_out);
        off_rt_transition(slot, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    { static int lg = 0; if (lg < 3 || ((s_fsr_frame_r % 600u) == 0 && port_stats_log())) { lg++; fprintf(stderr, "[FSR] frame %u upscaled (jitter %.3f,%.3f)%c", s_fsr_frame_r, jx, jy, 10); } }
}

/* Render thread, per non-clear draw: a jittered scene draw starts / continues
 * this frame's scene. */
/* RSX_AA_UV_JITTER (default off; 1, PORT_STATS_LOG=1 or PORT_DIAG=1 = on while an upscaler is on): screen-UV jitter
 * check. Only scene-surface draws are jittered, so a jittered draw that samples a
 * screen-sized buffer rendered by OTHER (un-jittered) passes -- a light pre-pass,
 * AO or shadow mask looked up by screen position -- reads it at a jitter-phase
 * dependent offset (flickering dark patches / crawling detail with DLSS on only).
 * Fall of Man has no such pass (forward lit; its screen-position lookups read the
 * scene's own depth, which the same jittered draws wrote), so this only reports:
 * "[AAUV]" once per (fragment program, unit, buffer). Render thread, no GPU work. */
static void fsr_uvjit_check(const D3D12DrawRecord* dr, int slot)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RSX_AA_UV_JITTER"); on = e ? atoi(e) : port_stats_log(); }
    if (!on || slot < 0) return;
    const OffRT* sr = &s_d3d.off_rt[slot];
    if (!sr->w || !sr->h) return;
    for (int u = 0; u < RSX_UNITS; u++) {
        const int t = dr->tex_rt[u];
        if (t < 0 || t == slot) continue;
        u32 w = 0, h = 0, off = 0; const char* kind;
        if (t < MAX_OFF_RTS)                 { w = s_d3d.off_rt[t].w; h = s_d3d.off_rt[t].h; off = s_d3d.off_rt[t].off; kind = "colour"; }
        else if ((t & 0xF000) == 0x1000)     { const int r = t & 0xFF; w = s_d3d.off_rt[r].w; h = s_d3d.off_rt[r].h; off = s_d3d.off_rt[r].off; kind = "depth of"; }
        else if ((t & 0xF000) == 0x8000 || (t & 0xF000) == 0x5000) {
            const int z = t & 0xFF;
            if (z >= MAX_ZETA || s_zt[z].off == dr->zeta_off) continue;   /* the scene's own (jittered) depth */
            w = s_zt[z].w; h = s_zt[z].h; off = s_zt[z].off; kind = "zeta";
        } else continue;
        if (!w || !h || off == sr->off) continue;
        /* screen-shaped (aspect within 10%) and at least quarter resolution */
        if ((u64)w * h * 16u < (u64)sr->w * sr->h) continue;
        const float a = (float)w / (float)h, as = (float)sr->w / (float)sr->h;
        if (a < as * 0.9f || a > as * 1.1f) continue;
        static u64 seen[64]; static int ns = 0;
        const u64 key = ((u64)dr->fp_addr << 32) ^ ((u64)u << 28) ^ off;
        int k = 0; for (int q = 0; q < ns; q++) if (seen[q] == key) { k = 1; break; }
        if (k || ns >= 64) continue;
        seen[ns++] = key;
        fprintf(stderr, "[AAUV] jittered scene draw fp=0x%08X unit %d samples un-jittered screen buffer (%s 0x%08X %ux%u, scene 0x%08X %ux%u): screen-UV jitter mismatch candidate%c",
                dr->fp_addr, u, kind, off, w, h, sr->off, sr->w, sr->h, 10);
    }
}
static void fsr_note_scene_draw(const D3D12DrawRecord* dr, int slot)
{
    if (dr->fsr_frame != s_fsr_frame_r) {
        s_fsr_frame_r = dr->fsr_frame;
        s_fsr_mv_started = 0; s_fsr_done = 0;
    }
    s_fsr_up_r = dr->fsr_up;
    s_fsr_slot = slot;
    fsr_uvjit_check(dr, slot);
}
/* Render thread, end of a presented frame: pick next frame's scene surface. */
static void fsr_frame_end(void)
{
    if (!fsr_mode()) return;
    {   /* RFOM_SPLIT_AA: split screen renders natively (no scene surface, no jitter) */
        static int was = 0; const int sp = fsr_split_paused();
        if (sp != was) { was = sp; static int n = 0;
            if (n++ < 20) fprintf(stderr, "[FSR] split screen %s%c", sp ?
                "on: DLSS / FSR / XeSS and frame generation paused, the two views render natively (RFOM_SPLIT_AA=1 keeps them)" :
                "off: the upscaler resumes", 10); }
        if (sp) {
            for (int i = 0; i < MAX_OFF_RTS; i++) s_fsr_cnt[i] = 0;
            g_fsr_scene_off = 0;
            s_fsr_done = 1;   /* no dispatch on a stale scene pick */
            return;
        }
    }
    int best = -1; u32 bn = 0;
    for (int i = 0; i < MAX_OFF_RTS; i++) {
        if (s_fsr_cnt[i] > bn) { bn = s_fsr_cnt[i]; best = i; }
        s_fsr_cnt[i] = 0;
    }
    if (best >= 0 && bn >= 30 && s_d3d.off_rt[best].res) {
        const OffRT* r = &s_d3d.off_rt[best];
        if (fsr_ensure(SC(r->w), SC(r->h), (DXGI_FORMAT)r->dxgi)) {
            if (g_fsr_scene_off != r->off) {
                fprintf(stderr, "[FSR] scene surface 0x%08X (%ux%u, %u draws)%c", r->off, r->w, r->h, bn, 10);
                g_fsr_scene_off = r->off;
            }
            { const u32 ow = SC(r->w), oh = SC(r->h);
              /* RFOM_DLSS_SNAP=1 (default): a share that gives a whole-pixel render size in
               * both axes (u = k / gcd(w, h), within 2%). The scene viewport is w * u
               * exactly while the upscaler is told round(w * u): 1278.72 px drawn into a
               * 1279 px input at 3840 x 33.3% -- the image 0.28 px off the jitter /
               * motion grid DLSS reprojects with (soft, slightly swimming edges). */
              static int sn = -1; if (sn < 0) sn = dlss_env_i("RFOM_DLSS_SNAP", 1, 0, 1);
              u32 g = ow, t2 = oh; while (t2) { const u32 t = g % t2; g = t2; t2 = t; }
              #define FSR_SNAP(x) ((sn && (x) < 1.0f && g >= 8u && fabsf(floorf((x) * (float)g + 0.5f) / (float)g - (x)) <= 0.02f * (x) && \
                                    floorf((x) * (float)g + 0.5f) > 0.0f) ? floorf((x) * (float)g + 0.5f) / (float)g : (x))
              const float base = FSR_SNAP(up_cfg());
              s_up_base = base;
              float u = base * dynres_tick(base, ow, oh);   /* RSX_DYN_RES: 1 = the configured share */
              if (u < 0.33f) u = 0.33f;
              u = FSR_SNAP(u);
              #undef FSR_SNAP
              static float logged = -1.0f; static int nlog = 0;
              if (u != g_up_next) g_up_next = u;   /* the FIFO thread applies it at its next frame boundary */
              if (!g_fsr_live) g_up_frac = u;      /* nothing records with it yet: the first upscaled frame has it */
              if (u != logged && (logged < 0.0f || !dynres_on() || nlog < 64)) { logged = u; nlog++;
                  fprintf(stderr, "[FSR] render resolution %.2f%% of output (%ux%u -> %ux%u, %.2f x %.2f px)%c", u * 100.0f,
                          (u32)(ow * u + 0.5f), (u32)(oh * u + 0.5f), ow, oh,
                          (double)((float)ow * u), (double)((float)oh * u), 10); } }
            InterlockedExchange(&g_fsr_live, 1);
            return;
        }
    }
    g_fsr_scene_off = 0;
}
