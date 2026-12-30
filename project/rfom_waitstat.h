/* rfom_waitstat: passive timing of the game's SPU job-list waits (see rfom_waitstat.cpp) */
#pragma once
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif
/* hooked at the end of the poll predicates func_005290DC (kind 0) / func_005296E4 (kind 1) */
void rfom_waitstat(int kind, uint32_t list, uint32_t lr, int done);
void rfom_waitstat_reset(void);
/* writes the table (frames > 0: per-frame columns too); no-op when off or empty */
void rfom_waitstat_dump(FILE* f, unsigned frames);
#ifdef __cplusplus
}
#endif
