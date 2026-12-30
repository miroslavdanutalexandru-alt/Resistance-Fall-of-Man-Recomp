/* V1 (r1_fsr_vk.h): the Vulkan engine's entry points, appended to a generated copy of CE's rsx_dlss.cpp so they share
 * its record-side state (scene target, jitter phase, camera votes, history). The CPU half mirrors rsx_dlss_run; the
 * GPU half (vector pass, FSR dispatch, copy back) is the Vulkan engine's (r1_fsr_vk_gpu.inc); its C++ helpers are
 * here: the vector pass's HLSL and its SPIR-V (glslang), and FSR 3.1's Vulkan backend (amd_fidelityfx_vk.dll). */
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include <mutex>
#include "ffx_api/ffx_api.h"
#include "ffx_api/ffx_upscale.h"
#include "ffx_api/vk/ffx_api_vk.h"
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/SPIRV/GlslangToSpv.h>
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

/* ---------------------------------------------------------------- V1 phase 2: the GPU half's C++ helpers */
namespace {
PfnFfxCreateContext r1f_create = nullptr;
PfnFfxDestroyContext r1f_destroy = nullptr;
PfnFfxQuery r1f_query = nullptr;
PfnFfxDispatch r1f_dispatch = nullptr;
ffxContext r1f_ctx = nullptr;
uint32_t r1f_rw = 0, r1f_rh = 0, r1f_w = 0, r1f_h = 0;
int r1f_mode = -1;

/* amd_fidelityfx_vk.dll next to the exe, else in FSR_DLL_DIR (the D3D12 path's rule) */
int r1f_load()
{
    static int done = 0, ok = 0;
    if (done) return ok;
    done = 1;
    wchar_t dir[MAX_PATH], path[MAX_PATH + 64];
    const char* fd = getenv("FSR_DLL_DIR");
    if (fd && *fd) MultiByteToWideChar(CP_ACP, 0, fd, -1, dir, MAX_PATH);
    else exe_dir(dir);
    _snwprintf(path, MAX_PATH + 64, L"%ls\\amd_fidelityfx_vk.dll", dir);
    HMODULE h = LoadLibraryW(path);
    if (h) {
        r1f_create = (PfnFfxCreateContext)(void*)GetProcAddress(h, "ffxCreateContext");
        r1f_destroy = (PfnFfxDestroyContext)(void*)GetProcAddress(h, "ffxDestroyContext");
        r1f_query = (PfnFfxQuery)(void*)GetProcAddress(h, "ffxQuery");
        r1f_dispatch = (PfnFfxDispatch)(void*)GetProcAddress(h, "ffxDispatch");
    }
    ok = h && r1f_create && r1f_destroy && r1f_query && r1f_dispatch;
    if (!ok) fprintf(stderr, "[FSR] %ls not found or incomplete%c", path, NL);
    return ok;
}
void r1f_message(uint32_t type, const wchar_t* m)
{
    static int n = 0;
    if (n++ < 40) fprintf(stderr, "[FSR] %s: %ls%c", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", m, NL);
}
}

/* The D3D12 path's ffx_create flags: the scene colour is 8-bit and gamma-like, depth 0 near / 1 far (infinite) */
uint32_t r1_fsr_vk_create_flags()
{
    return FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE | FFX_UPSCALE_ENABLE_DEPTH_INFINITE;
}

/* The D3D12 path's dispatch fields (rsx_dlss_run step 3) from the plan */
void r1_fsr_vk_fill_dispatch(const rsx_dlss_vk_plan* p, ffxDispatchDescUpscale* d)
{
    d->jitterOffset.x = p->fjx; d->jitterOffset.y = p->fjy;
    d->motionVectorScale.x = 1.0f; d->motionVectorScale.y = 1.0f;
    d->renderSize.width = p->rw; d->renderSize.height = p->rh;
    d->upscaleSize.width = p->w; d->upscaleSize.height = p->h;
    d->enableSharpening = p->sharpness > 0.0f; d->sharpness = p->sharpness;
    d->frameTimeDelta = p->dt_ms; d->preExposure = 1.0f; d->reset = p->reset != 0;
    d->cameraNear = p->nearp; d->cameraFar = p->farp; d->cameraFovAngleVertical = p->fov;
    d->viewSpaceToMetersFactor = 0.01f;   /* the game works in centimetres */
    d->flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
}

FfxApiResource r1_fsr_vk_res(const rsx_dlss_vk_image* im, uint32_t usage, uint32_t state)
{
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = im->fmt;
    ci.extent.width = im->w; ci.extent.height = im->h; ci.extent.depth = 1;
    ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = im->usage; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return ffxApiGetResourceVK((void*)im->img, ffxApiGetImageResourceDescriptionVK(im->img, ci, usage), state);
}

extern "C" {

int rsx_dlss_vk_wanted(void)
{
    cfg_load();
    return g.mode && !s_failed;
}

void rsx_dlss_vk_fail(const char* what, long long code) { fail(what, code); }

/* kCS with the storage images' formats spelled out (glslang would declare float2 as Rg32f; glslang ignores
 * DXC's [[vk::image_format]], its own spelling is [[spv::format_*]]) */
const char* rsx_dlss_vk_mv_hlsl(void)
{
    static std::string s;
    static int ok = -1;
    if (ok < 0) {
        s = kCS;
        const char* from[2] = { "RWTexture2D<float2> mv", "RWTexture2D<float> dz" };
        const char* to[2] = { "[[spv::format_rg16f]] RWTexture2D<float2> mv", "[[spv::format_r32f]] RWTexture2D<float> dz" };
        ok = 1;
        for (int i = 0; i < 2; i++) {
            const size_t at = s.find(from[i]);
            if (at == std::string::npos) { ok = 0; break; }
            s.replace(at, strlen(from[i]), to[i]);
        }
    }
    return ok ? s.c_str() : nullptr;
}

/* kMvPS (rsx_d3d12_engine.c) for the Vulkan engine: the same text, its cbuffer at the engine's fragment constants */
const char* rsx_dlss_vk_objmv_hlsl(void)
{
    return
        "[[vk::binding(1, 0)]] cbuffer M { float4 A0, A1, A2, A3, T0, T1, T2, T3, dims, flag; };\n"
        "float2 px(float4 q) { return float2(q.x / q.w * 0.5 + 0.5, 0.5 - q.y / q.w * 0.5) * dims.zw; }\n"
        "float4 main(float4 pos : SV_Position) : SV_Target {\n"
        "  if (flag.x < 0.5) return float4(30000, 0, 0, 0);\n"
        "  float4 c = float4(pos.x / dims.x * 2.0 - 1.0, 1.0 - pos.y / dims.y * 2.0, pos.z, 1.0);\n"
        "  float4 a = float4(dot(A0, c), dot(A1, c), dot(A2, c), dot(A3, c));\n"
        "  float4 t = float4(dot(T0, c), dot(T1, c), dot(T2, c), dot(T3, c));\n"
        "  if (a.w <= 1e-6 || t.w <= 1e-6) return float4(30000, 0, 0, 0);\n"
        "  return float4(px(t) - px(a), 0, 1);\n"
        "}\n";
}

/* OLD s_mg_hlsl's blur path as compute. OLD's vectors were UV (motionVectorScale = render size), CE's are render
 * pixels (scale 1): one frame's motion in output pixels is mc / (render / output). The scene's alpha is read where
 * the scene drew it: the top-left render part when upscaling (V1 phase 6a; OLD kept the output pixel's). OLD's weapon mask
 * (PORT_MBLUR_WEAPON_MASK) is not here: as on OLD's frames without one, taps that move less are weighted down. */
const char* rsx_dlss_vk_merge_hlsl(VkFormat scene_fmt)
{
    static const char* const body =
        "Texture2D<float4> src : register(t0);\n"
        "Texture2D<float4> scn : register(t1);\n"
        "Texture2D<float2> mvt : register(t2);\n"
        "@FMT@ RWTexture2D<float4> dst : register(u0);\n"
        "cbuffer K : register(b0) { float4 k; float4 r; };\n"
        "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {\n"
        "  if (id.x >= (uint)k.x || id.y >= (uint)k.y) return;\n"
        "  float2 p = float2(id.xy) + 0.5;\n"
        "  float4 c = src.Load(int3(id.xy, 0));\n"
        "  int2 qm = int2(r.xy) - 1;\n"
        "  float a = scn.Load(int3(min(int2(p * k.z), qm), 0)).a;\n"
        "  if (k.w > 0.0) {\n"
        "    float2 mc = mvt.Load(int3(min(int2(p * k.z), qm), 0));\n"
        "    float2 d = mc * (k.w / k.z);\n"
        "    float len = length(d), mx = k.x * 0.05;\n"
        "    if (len > mx) { d *= mx / len; len = mx; }\n"
        "    if (len >= 0.75) {\n"
        "      float lc = length(mc);\n"
        "      float3 acc = c.rgb; float ws = 1.0;\n"
        "      [unroll] for (int i = 0; i < 8; i++) {\n"
        "        float t = ((float)i + 0.5) / 8.0 - 0.5;\n"
        "        float2 sp = clamp(p + d * t, float2(0, 0), k.xy - 1.0);\n"
        "        float2 mt = mvt.Load(int3(min(int2(sp * k.z), qm), 0));\n"
        "        float w = saturate(length(mt) / max(lc, 1e-6));\n"
        "        acc += src.Load(int3(int2(sp), 0)).rgb * w; ws += w;\n"
        "      }\n"
        "      c.rgb = acc / ws;\n"
        "    }\n"
        "  }\n"
        "  dst[id.xy] = float4(c.rgb, a);\n"
        "}\n";
    static std::string s[3];
    int i;
    const char* spell;
    switch (scene_fmt) {
    case VK_FORMAT_R8G8B8A8_UNORM:      i = 0; spell = "[[spv::format_rgba8]]"; break;
    case VK_FORMAT_R16G16B16A16_SFLOAT: i = 1; spell = "[[spv::format_rgba16f]]"; break;
    case VK_FORMAT_R32G32B32A32_SFLOAT: i = 2; spell = "[[spv::format_rgba32f]]"; break;
    default: return nullptr;
    }
    if (s[i].empty()) {
        s[i] = body;
        s[i].replace(s[i].find("@FMT@"), 5, spell);
    }
    return s[i].c_str();
}

int rsx_dlss_vk_mblur_of(const char* v)
{
    const int n = v && *v ? atoi(v) : 0;
    return n < 0 ? 0 : n > 100 ? 100 : n;
}
int rsx_dlss_vk_mblur(void)
{
    static int v = -1;
    if (v < 0) {
        v = rsx_dlss_vk_mblur_of(getenv("PORT_MBLUR"));
        if (v) fprintf(stderr, "[FSR] motion blur %d%% (PORT_MBLUR; no weapon mask on CE)%c", v, NL);
    }
    return v;
}
int rsx_dlss_vk_keep_alpha(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RFOM_FSR_ALPHA"); v = !(e && *e == '0'); }
    return v;
}

static uint32_t r1f_spirv(const char* hlsl, EShLanguage stage, int shift, uint32_t** words, char* log, uint32_t log_size)
{
    static std::once_flag once;
    static bool init_ok = false;
    std::call_once(once, [] { init_ok = glslang::InitializeProcess(); });
    if (log && log_size) log[0] = 0;
    if (!hlsl || !words || !init_ok) return 0;
    const EShMessages msgs = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules | EShMsgReadHlsl);
    glslang::TShader sh(stage);
    const char* strings[1] = { hlsl };
    sh.setStrings(strings, 1);
    sh.setEnvInput(glslang::EShSourceHlsl, stage, glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_3);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
    sh.setEntryPoint("main");
    sh.setAutoMapBindings(false);
    if (shift) {
        sh.setShiftBinding(glslang::EResTexture, R1_FSR_VK_BIND_T);
        sh.setShiftBinding(glslang::EResImage, R1_FSR_VK_BIND_U);
        sh.setShiftBinding(glslang::EResUav, R1_FSR_VK_BIND_U);
        sh.setShiftBinding(glslang::EResUbo, R1_FSR_VK_BIND_B);
    }
    if (!sh.parse(GetDefaultResources(), 100, false, msgs)) {
        if (log && log_size) snprintf(log, log_size, "HLSL parse: %s", sh.getInfoLog());
        return 0;
    }
    glslang::TProgram prog;
    prog.addShader(&sh);
    if (!prog.link(msgs) || !prog.mapIO()) {
        if (log && log_size) snprintf(log, log_size, "HLSL link: %s", prog.getInfoLog());
        return 0;
    }
    std::vector<unsigned int> spv;
    spv::SpvBuildLogger logger;
    glslang::SpvOptions opts;
    opts.disableOptimizer = false;
    glslang::GlslangToSpv(*prog.getIntermediate(stage), spv, &logger, &opts);
    if (spv.empty()) {
        if (log && log_size) snprintf(log, log_size, "SPIR-V: %s", logger.getAllMessages().c_str());
        return 0;
    }
    *words = (uint32_t*)malloc(spv.size() * 4);
    if (!*words) return 0;
    memcpy(*words, spv.data(), spv.size() * 4);
    return (uint32_t)spv.size();
}

uint32_t rsx_dlss_vk_cs_spirv(const char* hlsl, uint32_t** words, char* log, uint32_t log_size)
{
    return r1f_spirv(hlsl, EShLangCompute, 1, words, log, log_size);
}

uint32_t rsx_dlss_vk_ps_spirv(const char* hlsl, uint32_t** words, char* log, uint32_t log_size)
{
    return r1f_spirv(hlsl, EShLangFragment, 0, words, log, log_size);
}

/* FSR 3.1 for the plan's sizes (the D3D12 path's ffx_create, with the Vulkan backend). Remade when they change: the
 * caller has waited for the GPU. 0 = FSR off for this run (s_failed). */
int rsx_dlss_vk_ffx_create(VkDevice dev, VkPhysicalDevice phys, PFN_vkGetDeviceProcAddr gdpa, const rsx_dlss_vk_plan* p)
{
    if (!p || s_failed) return 0;
    if (r1f_ctx && r1f_rw == p->rw && r1f_rh == p->rh && r1f_w == p->w && r1f_h == p->h && r1f_mode == p->mode) return 1;
    if (!r1f_load()) { fail("FSR (amd_fidelityfx_vk.dll)", 0); return 0; }
    if (r1f_ctx) { r1f_destroy(&r1f_ctx, nullptr); r1f_ctx = nullptr; }
    ffxCreateBackendVKDesc be = {};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.vkDevice = dev; be.vkPhysicalDevice = phys; be.vkDeviceProcAddr = gdpa;
    ffxCreateContextDescUpscale cd = {};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE; cd.header.pNext = &be.header;
    cd.flags = r1_fsr_vk_create_flags();
    cd.maxRenderSize.width = p->rw; cd.maxRenderSize.height = p->rh;
    cd.maxUpscaleSize.width = p->w; cd.maxUpscaleSize.height = p->h;
    cd.fpMessage = r1f_message;
    ffxOverrideVersion ov = {};
    if (g.fsr_ver[0]) {   /* FSR_VERSION: a provider by name, as the D3D12 path */
        uint64_t cnt = 0;
        ffxQueryDescGetVersions q = {};
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS; q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = dev; q.outputCount = &cnt;
        if (r1f_query(nullptr, &q.header) == FFX_API_RETURN_OK && cnt > 0 && cnt < 32) {
            uint64_t ids[32] = {0}; const char* names[32] = {0};
            q.versionIds = ids; q.versionNames = names;
            if (r1f_query(nullptr, &q.header) == FFX_API_RETURN_OK)
                for (uint64_t i = 0; i < cnt; i++)
                    if (names[i] && strstr(names[i], g.fsr_ver)) {
                        ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION; ov.versionId = ids[i];
                        ov.header.pNext = cd.header.pNext; cd.header.pNext = &ov.header;
                        fprintf(stderr, "[FSR] FSR_VERSION=%s: using %s%c", g.fsr_ver, names[i], NL);
                        break;
                    }
        }
    }
    const ffxReturnCode_t r = r1f_create(&r1f_ctx, &cd.header, nullptr);
    if (r != FFX_API_RETURN_OK || !r1f_ctx) { fail("FSR context creation (Vulkan)", r); r1f_ctx = nullptr; return 0; }
    const char* provider = "?";
    ffxQueryGetProviderVersion pv = {};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (r1f_query(&r1f_ctx, &pv.header) == FFX_API_RETURN_OK && pv.versionName) provider = pv.versionName;
    r1f_rw = p->rw; r1f_rh = p->rh; r1f_w = p->w; r1f_h = p->h; r1f_mode = p->mode;
    fprintf(stderr, "[FSR] %s %ux%u -> %ux%u created on Vulkan (provider %s, sharpening %.2f)%c", kFsrName[p->mode],
            p->rw, p->rh, p->w, p->h, provider, p->sharpness, NL);
    return 1;
}

int rsx_dlss_vk_ffx_dispatch(VkCommandBuffer cmd, const rsx_dlss_vk_image* color, const rsx_dlss_vk_image* depth,
                             const rsx_dlss_vk_image* mv, const rsx_dlss_vk_image* out, const rsx_dlss_vk_plan* p)
{
    if (!r1f_ctx || !p) return 0;
    ffxDispatchDescUpscale d = {};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = cmd;
    d.color = r1_fsr_vk_res(color, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.depth = r1_fsr_vk_res(depth, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.motionVectors = r1_fsr_vk_res(mv, FFX_API_RESOURCE_USAGE_READ_ONLY, FFX_API_RESOURCE_STATE_COMPUTE_READ);
    d.output = r1_fsr_vk_res(out, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    r1_fsr_vk_fill_dispatch(p, &d);
    const ffxReturnCode_t rc = r1f_dispatch(&r1f_ctx, &d.header);
    if (rc != FFX_API_RETURN_OK) { static int n = 0; if (n++ < 5) fprintf(stderr, "[FSR] Vulkan dispatch failed (%u)%c", (unsigned)rc, NL); return 0; }
    return 1;
}

/* The GPU is idle (engine shutdown) */
void rsx_dlss_vk_ffx_destroy(void)
{
    if (r1f_ctx && r1f_destroy) r1f_destroy(&r1f_ctx, nullptr);
    r1f_ctx = nullptr; r1f_mode = -1; r1f_rw = r1f_rh = r1f_w = r1f_h = 0;
    s_hist_ok = 0;
}

}