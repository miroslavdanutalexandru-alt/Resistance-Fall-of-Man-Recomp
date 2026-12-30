/* C21: SET_WINDOW_OFFSET (0x02B8: x [15:0], y [31:16]) moves the RSX window
 * origin inside the surface, as OLD RSX_WINDOW_OFFSET did on D3D12
 * (rsx_d3d12_backend.c 15462-15500, rsx_ext_state.h rsx_window_viewport):
 * the viewport and the guest scissor/clear rectangle move by the offset.
 * The viewport keeps its place when the moved one is degenerate or leaves
 * the target, as OLD's did. RSX_WINDOW_OFFSET=0 ignores the register. */
#ifndef R1_WINDOW_OFFSET_H
#define R1_WINDOW_OFFSET_H

#include <stdint.h>
#include <stdlib.h>

#define R1_M_WINDOW_OFFSET 0x02B8u

static inline int r1_wo_on(void)
{
    static int v = -1;
    if (v < 0) {
        const char* e = getenv("RSX_WINDOW_OFFSET");
        v = !(e && e[0] == '0');
    }
    return v;
}

static inline uint32_t r1_wo_x(uint32_t wo) { return r1_wo_on() ? (wo & 0xFFFFu) : 0u; }
static inline uint32_t r1_wo_y(uint32_t wo) { return r1_wo_on() ? (wo >> 16) : 0u; }

/* vx..vh: VIEWPORT_HORIZONTAL/VERTICAL; translate: VIEWPORT_TRANSLATE x,y
 * (window coordinates), moved in place; tw x th: the target. */
static inline void r1_wo_viewport(uint32_t wo, uint32_t vx, uint32_t vy, uint32_t vw, uint32_t vh,
                                  uint32_t tw, uint32_t th, float translate[2])
{
    const uint32_t ox = r1_wo_x(wo), oy = r1_wo_y(wo);
    if (!ox && !oy) return;
    const uint32_t x = vx + ox, y = vy + oy;
    if (vw < 2u || vh < 2u || x + vw > tw || y + vh > th) return;
    translate[0] += (float)ox;
    translate[1] += (float)oy;
}

#endif
