#pragma once
#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t off, raw; /* resolved guest upload address and raw RSX offset for RT matching */
    uint32_t w, h, fmt, ctrl1, pitch;
    uint32_t mips; /* cube face stride includes the whole mip pyramid */
    int cube, set;
    uint32_t xmask; /* lanes re-centred to signed */
    uint32_t freg, filter, address, ctrl0;
} R1DrawTexture;

/* Replay mutates these snapshots. Keep all units private, including unset ones. */
static inline void r1_pack_textures(R1DrawTexture* dst, int* rt, int* slot,
                                    const R1DrawTexture* src, size_t units)
{
    memcpy(dst, src, units * sizeof *dst);
    for (size_t i = 0; i < units; ++i) rt[i] = -1;
    *slot = -1;
}
