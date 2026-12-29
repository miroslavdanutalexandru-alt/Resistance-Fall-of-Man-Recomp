#pragma once
#include <stdint.h>
#include "rsx_prim_assembly.h"

#ifdef __cplusplus
extern "C" {
#endif
int r1_chimera_decode(const uint8_t* src, uint32_t count, int is16, int restart,
                      uint32_t* dst, uint32_t* low, uint32_t* high);
int r1_chimera_begin_fan(rsx_strip_carry* carry, uint32_t* dst, uint32_t capacity,
                         uint32_t first, uint32_t count);
void r1_chimera_present(int ok);
#ifdef __cplusplus
}
#endif
