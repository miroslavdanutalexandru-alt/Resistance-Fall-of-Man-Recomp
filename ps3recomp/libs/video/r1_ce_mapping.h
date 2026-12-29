#pragma once

#ifdef R1_CE_MAPPING
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void r1_ce_mapping_begin(void);
void r1_ce_mapping_end(void);
uint64_t r1_ce_mapping_epoch(void);
#ifdef __cplusplus
}
#endif
#else
#define r1_ce_mapping_begin() ((void)0)
#define r1_ce_mapping_end() ((void)0)
#endif
