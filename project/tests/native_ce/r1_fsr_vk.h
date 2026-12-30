/* V1: OLD's FSR 3.1 native AA (rsx_fsr.inc, RSX_FSR=1) on CE's Vulkan engine.
 *
 * CE's rsx_dlss.cpp already has the record side the OLD build had: the scene target by votes, the Halton jitter in
 * the scene draws' viewport epilogue, the camera from the scene draws' transform constants and the objects' motion
 * blocks. Only its encode side is D3D12. r1_fsr_vk.inc (appended to a generated copy of rsx_dlss.cpp, so it shares
 * that file's state) adds the Vulkan engine's entry points:
 *
 *   rsx_dlss_vk_ready   the Vulkan engine has FSR: the record side starts jittering (OLD: 8 phases at 1x)
 *   rsx_dlss_vk_begin   the run's CPU half (rsx_dlss_run's): render size, jitter, camera, cut / history reset,
 *                       the vector pass constants and FSR's camera parameters; 0 = nothing to dispatch
 *   rsx_dlss_vk_end     its bookkeeping once the GPU work is recorded (ok) or failed
 */
#ifndef R1_FSR_VK_H
#define R1_FSR_VK_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rsx_dlss_vk_plan {
    uint32_t w, h;          /* the scene target (output) */
    uint32_t rw, rh;        /* the render part (= w x h for native AA) */
    int mode;               /* 0 Native AA, 1 Quality, 2 Balanced, 3 Performance */
    float jx, jy;           /* this frame's jitter, render pixels (+x right, +y down) */
    float fjx, fjy;         /* the jitter as reported to FSR (DLSS_JSIGN applied) */
    float k[44];            /* the vector pass constants (rsx_dlss.cpp kCS: ic, pv, dims, opt, outd) */
    int mv_on, cut, reset;
    float nearp, farp, fov; /* FSR's camera (cm, radians) */
    float dt_ms;
    float sharpness;        /* 0 = no RCAS */
    int cam_valid;
} rsx_dlss_vk_plan;

int  rsx_dlss_vk_ready(float host_scale);
int  rsx_dlss_vk_begin(uint32_t w, uint32_t h, int objmv_drawn, rsx_dlss_vk_plan* p);
void rsx_dlss_vk_end(const rsx_dlss_vk_plan* p, int ok);
uint32_t rsx_dlss_vk_phases(float ratio);

/* Phase 2, the GPU half's helpers (r1_fsr_vk.inc) for the engine's r1_fsr_vk_gpu.inc:
 *   rsx_dlss_vk_wanted     FSR is configured (the device then enables what FSR 3.1's Vulkan backend needs)
 *   rsx_dlss_vk_mv_hlsl    the vector pass (rsx_dlss.cpp kCS) with its storage formats for Vulkan; NULL = kCS changed
 *   rsx_dlss_vk_cs_spirv   HLSL compute -> SPIR-V (glslang; malloc'd words, their count; 0 = failed, see log)
 *   rsx_dlss_vk_ffx_*      FSR 3.1 (amd_fidelityfx_vk.dll): create for the plan's sizes, dispatch, destroy */
#define R1_FSR_VK_BIND_T 0u    /* t0 depth, t4 last frame's depth, t5 objects' vectors */
#define R1_FSR_VK_BIND_U 8u    /* u0 vectors, u1 linear depth */
#define R1_FSR_VK_BIND_B 16u   /* b0 the plan's k[44] */
int rsx_dlss_vk_wanted(void);
void rsx_dlss_vk_fail(const char* what, long long code);   /* FSR off for this run (rsx_dlss.cpp fail) */
const char* rsx_dlss_vk_mv_hlsl(void);
uint32_t rsx_dlss_vk_cs_spirv(const char* hlsl, uint32_t** words, char* log, uint32_t log_size);
/* Phase 4, the objects' motion draws (rsx_d3d12_engine.c kMvPS / eng_encode_mv_draw):
 *   rsx_dlss_vk_objmv_hlsl  kMvPS, its cbuffer M (160 bytes) at the engine's fragment constants (binding 1, set 0)
 *   rsx_dlss_vk_ps_spirv    HLSL pixel shader -> SPIR-V, bindings as written (as rsx_dlss_vk_cs_spirv) */
#define R1_FSR_VK_MV_CB_BYTES 160u
const char* rsx_dlss_vk_objmv_hlsl(void);
uint32_t rsx_dlss_vk_ps_spirv(const char* hlsl, uint32_t** words, char* log, uint32_t log_size);
/* The merge (OLD rsx_fsr.inc fsr_merge, v165d): FSR's colour back over the scene WITHOUT its alpha (the game keeps a
 * mask in the scene's alpha that its composite uses), and PORT_MBLUR's motion blur in the same pass (V14).
 *   rsx_dlss_vk_merge_hlsl  the compute pass for a scene target of this format (t0 FSR's output, t1 the scene as
 *                           drawn, t2 the vectors, u0 the result, b0 R1_FSR_VK_MERGE_K); NULL = no storage spelling
 *   rsx_dlss_vk_keep_alpha  RFOM_FSR_ALPHA (default 1; 0 = FSR's whole RGBA copied back, the V1 build, unless
 *                           PORT_MBLUR runs the pass anyway: OLD's merge always kept the scene's alpha)
 *   rsx_dlss_vk_mblur       PORT_MBLUR 0..100 (default 0 = off, the PS3 look); rsx_dlss_vk_mblur_of parses one value */
#define R1_FSR_VK_MERGE_K 32u   /* k: W, H, render / output, blur strength; r: render W, H */
int rsx_dlss_vk_keep_alpha(void);
int rsx_dlss_vk_mblur(void);
int rsx_dlss_vk_mblur_of(const char* v);
#ifdef VK_VERSION_1_0
const char* rsx_dlss_vk_merge_hlsl(VkFormat scene_fmt);
typedef struct rsx_dlss_vk_image {
    VkImage img;
    VkFormat fmt;
    uint32_t w, h;
    VkImageUsageFlags usage;
} rsx_dlss_vk_image;
int  rsx_dlss_vk_ffx_create(VkDevice dev, VkPhysicalDevice phys, PFN_vkGetDeviceProcAddr gdpa, const rsx_dlss_vk_plan* p);
int  rsx_dlss_vk_ffx_dispatch(VkCommandBuffer cmd, const rsx_dlss_vk_image* color, const rsx_dlss_vk_image* depth,
                              const rsx_dlss_vk_image* mv, const rsx_dlss_vk_image* out, const rsx_dlss_vk_plan* p);
#endif
void rsx_dlss_vk_ffx_destroy(void);

#ifdef __cplusplus
}
#endif
#endif
