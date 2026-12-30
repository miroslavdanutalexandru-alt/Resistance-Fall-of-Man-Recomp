/* Y13 (OLD RSX_BORDER_COLOR, rsx_d3d12_backend.c:3734/3760): a BORDER unit
 * samples SET_TEXTURE_BORDER_COLOR outside 0..1, not transparent black. CE's
 * draw engine already reduces the colour to rsx_be_sampler_desc.border
 * (eng_border_class: 0 transparent black, 1 opaque black, 2 opaque white or a
 * depth map's 1.0, 3 other) and the Metal backend honours it; the Vulkan
 * engine dropped it. Same contract as Metal: 0-2 exact core border colours,
 * 3 clamps its BORDER axes to the edge texel (rsx_draw_engine.h). Shadow
 * compares do not use the sampler (rsx_fp_decompiler _rsx_depth reads the
 * border R itself). RSX_BORDER_COLOR=0: always transparent black (old). */
#ifndef R1_BORDER_H
#define R1_BORDER_H
#include <stdlib.h>

static int r1_border_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RSX_BORDER_COLOR"); on = !(e && e[0] == '0' && !e[1]); }
    return on;
}

static inline unsigned r1_border_class(unsigned border, int on)
{
    return on ? border & 3u : 0u;
}

static inline VkBorderColor r1_border_apply(unsigned cls, VkSamplerAddressMode* u,
                                            VkSamplerAddressMode* v, VkSamplerAddressMode* w)
{
    if (cls == 3u) {
        VkSamplerAddressMode* ax[3] = { u, v, w };
        for (int i = 0; i < 3; i++)
            if (*ax[i] == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER) *ax[i] = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return cls == 2u ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
         : cls == 1u ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK
                     : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}
#endif
