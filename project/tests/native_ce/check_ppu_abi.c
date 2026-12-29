#include <stddef.h>
#include "lv2_syscall_table.h"

/* Compiled once against each runtime. The lifted code passes this object
 * directly to CE; pointer-compatible declarations are not enough. */
_Static_assert(sizeof(ppu_context) == 1104, "PPU context size");
_Static_assert(_Alignof(ppu_context) == 16, "PPU context alignment");
_Static_assert(sizeof(lv2_syscall_table) == 1024 * sizeof(lv2_syscall_fn), "LV2 slots");
_Static_assert(offsetof(lv2_syscall_table, handlers) == 0, "LV2 dispatch");
#define FIELD(name, offset) _Static_assert(offsetof(ppu_context, name) == offset, #name)
FIELD(gpr, 0);
FIELD(fpr, 256);
FIELD(vr, 512);
FIELD(cr, 1024);
FIELD(lr, 1032);
FIELD(ctr, 1040);
FIELD(xer, 1048);
FIELD(fpscr, 1052);
FIELD(vscr, 1056);
FIELD(cia, 1064);
FIELD(thread_id, 1072);
FIELD(reserve_addr, 1080);
FIELD(reserve_value, 1088);
FIELD(reserve_valid, 1096);
FIELD(vrsave, 1100);
