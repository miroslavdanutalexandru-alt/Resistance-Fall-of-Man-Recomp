#pragma once

/* Only the isolated writer fixture opts in. These boundaries revoke snapshots;
 * they do not synchronize reads of live guest memory. */
#ifdef R1_CE_OFFLINE_WRITERS
#include "../libs/video/r1_ce_mapping.h"
#define R1_CE_WRITE_BEGIN() r1_ce_mapping_begin()
#define R1_CE_WRITE_END() r1_ce_mapping_end()
#else
#define R1_CE_WRITE_BEGIN() ((void)0)
#define R1_CE_WRITE_END() ((void)0)
#endif
