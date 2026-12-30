/* rfom_waitstat: passive timing of the game's SPU job-list waits (see rfom_waitstat.cpp) */
#pragma once
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif
/* hooked at the end of the poll predicates func_005290DC (kind 0) / func_005296E4 (kind 1) */
void rfom_waitstat(int kind, uint32_t list, uint32_t lr, int done);
/* kind 2: a whole tagged wait function (rfom_ftw_span, stubs.cpp), dt in ns */
int  rfom_waitstat_on(void);
void rfom_waitstat_span(uint32_t tag, uint32_t lr, uint64_t ns);
/* kind 3: RSX label/report poll loops (func_0007F01C flip label, func_000D7570 PPU worker-job wait (not RSX),
 * func_00091CA0 report): called at each check, done = the condition held */
void rfom_rsxwait(uint32_t site, uint32_t lr, int done);
void rfom_waitstat_reset(void);
/* writes the table (frames > 0: per-frame columns too); no-op when off or empty */
void rfom_waitstat_dump(FILE* f, unsigned frames);
#ifdef __cplusplus
}
#endif
