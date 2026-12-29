#include "ppu_context.h"
#include "ps3emu/error_codes.h"

extern int chimera_native_ce_recycle_checked(uint32_t ctx, uint32_t words);

void hle_gcm_callback(ppu_context* ctx)
{
    const uint32_t ea = (uint32_t)ctx->gpr[3];
    const uint32_t words = (uint32_t)ctx->gpr[4];
    ctx->gpr[3] = chimera_native_ce_recycle_checked(ea, words)
        ? CELL_OK : (uint32_t)CELL_GCM_ERROR_INVALID_VALUE;
}
