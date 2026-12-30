#pragma once
#include <stddef.h>
#include "spu_context.h"

/* CE 3d6585f8 (SPURS admission pin) spu_context layout, force-included in the
 * R1 SPU images and tests built against it (R1_CE_SPU_ABI). tools/local_port's
 * r2_ce_spu_abi.h pins the older layout: this one grows after resident_code. */
#ifdef __cplusplus
#define R1_ABI_ASSERT static_assert
#else
#define R1_ABI_ASSERT _Static_assert
#endif
R1_ABI_ASSERT(sizeof(spu_context) == 269440, "CE SPU context size");
R1_ABI_ASSERT(offsetof(spu_context, ls) == 264192, "CE local store pointer");
R1_ABI_ASSERT(offsetof(spu_context, resv_ea) == 265664, "CE reservation");
R1_ABI_ASSERT(offsetof(spu_context, resident_code) == 265824, "CE overlay table");
R1_ABI_ASSERT(offsetof(spu_context, host_depth) == 266288, "CE host call depth");
R1_ABI_ASSERT(offsetof(spu_context, trampoline_fn) == 266296, "CE trampoline");
#undef R1_ABI_ASSERT
