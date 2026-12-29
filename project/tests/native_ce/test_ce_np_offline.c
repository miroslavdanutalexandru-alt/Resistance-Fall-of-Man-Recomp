#include "ppu_context.h"
#include "sceNp.h"
#include "port_online.h"

void np_register_ctx(void);
int (*g_np_signed_in_hook)(void);
static int enabled;
static unsigned registrations;
static void (*request)(ppu_context*);

int port_online_enabled(void) { return enabled; }
int port_online_authenticated(void) { return 0; }

void ps3_hle_register_ctx(uint32_t id, const char* name, void (*fn)(ppu_context*))
{
    (void)name;
    ++registrations;
    if (id == 0x7E2FEF28u) request = fn;
}

int main(void)
{
    ppu_context ctx = {0};
    np_register_ctx();
    if (!request || !g_np_signed_in_hook || g_np_signed_in_hook()) return 1;
    request(&ctx);
    if ((uint32_t)ctx.gpr[3] != SCE_NP_ERROR_OFFLINE) return 2;
    enabled = 1;
    registrations = 0;
    np_register_ctx();
    return registrations || g_np_signed_in_hook();
}
