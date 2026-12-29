#include "ppu_context.h"
#include "sceNp.h"
#include "port_online.h"
#include "ps3emu/nid.h"

extern int (*g_np_signed_in_hook)(void);
extern void ps3_hle_register_ctx(uint32_t, const char*, void (*)(ppu_context*));

static void np_offline(ppu_context* ctx)
{
    ctx->gpr[3] = (uint64_t)(int32_t)SCE_NP_ERROR_OFFLINE;
}

void np_register_ctx(void)
{
    /* The shared provider registers first. Never replace its handlers or
     * treat configured credentials as proof of authentication. */
    g_np_signed_in_hook = port_online_authenticated;
    if (port_online_enabled()) return;
    static const char* const calls[] = {
        "sceNpManagerRequestTicket", "sceNpManagerRequestTicket2",
        "sceNpManagerGetTicket", "sceNpManagerGetTicketParam"
    };
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i)
        ps3_hle_register_ctx(ps3_compute_nid(calls[i]), calls[i], np_offline);
}
