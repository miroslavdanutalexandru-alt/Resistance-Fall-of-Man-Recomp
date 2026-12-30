/* C27, OLD RSX_VTX_EXACT (default 1): S1 and CMP vertex attributes normalised as
 * RPCS3's vertex fetch does -- S1 (x + 0.5) / 32767.5, so -32768 is exactly -1
 * and 32767 exactly 1; CMP's 11/11/10-bit fields as the 16-bit fixed point they
 * widen to, / 32767. RSX_VTX_EXACT=0 keeps CE's x / 32767 and x / 1023, x / 511.
 * Included into the generated copy of CE's rsx_vertex_compact.c. */
#ifndef R1_VTX_EXACT_H
#define R1_VTX_EXACT_H
#include <stdlib.h>

static int r1_vtx_exact_v = -1;
static inline int r1_vtx_exact(void)
{
    int v = r1_vtx_exact_v;
    if (v < 0) {
        const char* e = getenv("RSX_VTX_EXACT");
        v = e ? atoi(e) != 0 : 1;
        r1_vtx_exact_v = v;
    }
    return v;
}
static inline float r1_vtx_s1(int s)
{
    return r1_vtx_exact() ? ((float)s + 0.5f) / 32767.5f : (float)s / 32767.0f;
}
/* x, y, z already sign-extended from 11, 11 and 10 bits */
static inline void r1_vtx_cmp(int x, int y, int z, float* out)
{
    if (r1_vtx_exact()) {
        out[0] = (float)(x * 32) / 32767.0f; out[1] = (float)(y * 32) / 32767.0f;
        out[2] = (float)(z * 64) / 32767.0f;
    } else {
        out[0] = (float)x / 1023.0f; out[1] = (float)y / 1023.0f; out[2] = (float)z / 511.0f;
    }
}
#endif
