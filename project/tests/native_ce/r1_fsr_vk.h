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

#ifdef __cplusplus
}
#endif
#endif
