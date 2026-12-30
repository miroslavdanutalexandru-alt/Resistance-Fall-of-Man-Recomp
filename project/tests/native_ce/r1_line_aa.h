/* C25: LINE_SMOOTH_ENABLE (0x03BC) draws antialiased lines, as OLD's RSX_LINE_AA
 * (rsx_d3d12_backend.c: st->line_smooth -> RSX_X_LINE_AA -> AntialiasedLineEnable).
 * On CE the flag rides in blend_mrt bit 0 (decode keeps only bits 1-3 of 0x036C, and the
 * backends read bit r for r >= 1 only); the Vulkan engine turns it into
 * VK_LINE_RASTERIZATION_MODE_RECTANGULAR_SMOOTH for line pipelines where the device offers
 * smoothLines. RSX_LINE_AA=0 turns it off (OLD's atoi rule). */
#ifndef R1_LINE_AA_H
#define R1_LINE_AA_H
#include <stdlib.h>

#define R1_M_LINE_SMOOTH 0x03BCu

static inline int r1_line_aa_on(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RSX_LINE_AA"); v = e ? atoi(e) != 0 : 1; }
    return v;
}

/* The blend_mrt bit for the draw: OLD's line_smooth is "data != 0". */
static inline unsigned r1_line_aa_bit(unsigned line_smooth_reg)
{
    return (r1_line_aa_on() && line_smooth_reg != 0) ? 1u : 0u;
}

/* Pipeline class 1 = lines (eng_build_pso_ex). */
static inline int r1_line_aa_pso(int cls, unsigned blend_mrt, int smooth_lines)
{
    return cls == 1 && (blend_mrt & 1u) && smooth_lines;
}

#endif
