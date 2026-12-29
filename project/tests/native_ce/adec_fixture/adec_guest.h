#include "cellAdec.h"
#include "ffmpeg_runtime.h"
#include "ppu_context.h"
#include "ppu_memory.h"
#include "ps3emu/guest_call.h"
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static u8 arena[0x600000];
u8 *vm_base = arena;
u32 ppu_hle_inject_base = 0x100000;
PPU_THREAD_LOCAL ppu_context *g_active_ctx;
u32 g_ww_lo, g_ww_hi;
int g_resv_store_active, g_spu_coh_armed;
int spu_coh_is_reserved(u32 addr) { return 0; }
void spu_lockline_lock(void) { abort(); }
void spu_lockline_unlock(void) { abort(); }
void spu_coh_notify_write(u32 addr) { abort(); }
void ppu_resv_break_store(uint64_t ea) { abort(); }
void ps3_ww_report_inline(u32 addr, uint64_t val, int width) { abort(); }

enum { TYPE = 32, CB = 40, HANDLE = 56, PARAM = 64, AU = 128, DATA = 160, ITEM = 192, OUT = 256 };
static int events;
static void callback(u32 opd, u64 h, u64 msg, u64 data, u64 arg, u64 e, u64 f, u64 g, u64 i)
{
    assert(opd == 123 && h == 0 && arg == 456);
    if (events++ == 0) {
        assert(msg == CELL_ADEC_MSG_TYPE_AUDONE && data == AU);
        // The demuxer can immediately reuse both buffers.
        memset(arena + AU, 0, 24);
        arena[DATA] = 0;
    } else {
        assert(msg == CELL_ADEC_MSG_TYPE_PCMOUT && data == 0);
    }
}
ps3_guest_caller_fn g_ps3_guest_caller = callback;
