#include "cellAvconfExt.h"
#include "ppu_context.h"
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static u8 arena[512];
u8 *vm_base = arena;
static int channels;
int cellAudio_host_channels(void) { return channels; }
s32 cellAudioOutConfigure(u32, void *, void *, u32);
void ps3_hle_register_ctx(uint32_t nid, const char *name, void (*fn)(ppu_context *)) {}

uint32_t g_ww_lo, g_ww_hi;
int g_resv_store_active, g_spu_coh_armed;
int spu_coh_is_reserved(uint32_t addr) { return 0; }
void spu_lockline_lock(void) { abort(); }
void spu_lockline_unlock(void) { abort(); }
void spu_coh_notify_write(uint32_t addr) { abort(); }
void ppu_resv_break_store(uint64_t ea) { abort(); }
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) { abort(); }

int main(void)
{
    const int modes[] = {2, 6, 8};
    for (int i = 0; i < 3; ++i) {
        channels = modes[i];
        memset(arena, 0xcc, sizeof arena);
        arena[32] = channels == 8 ? 2 : 8;
        assert(cellAudioOutConfigure(0, (void *)32, NULL, 0) == 0);
        assert(cellAudioOutGetSoundAvailability(0, CELL_AUDIO_OUT_CODING_TYPE_LPCM,
               CELL_AUDIO_OUT_FS_48KHZ, 0) == (channels == 8 ? 8 : 6));
        assert(cellAudioOutGetConfiguration(0, (void *)64, NULL, 0) == 0);
        assert(arena[64] == channels && arena[65] == CELL_AUDIO_OUT_CODING_TYPE_LPCM);
        assert(cellAudioOutGetState(0, 0, (void *)96) == 0);
        assert(arena[105] == channels && arena[106] == CELL_AUDIO_OUT_FS_48KHZ);
        assert(arena[112] == 0xcc);
        assert(cellAudioOutGetDeviceInfo(0, 0, (void *)128) == 0);
        assert(arena[129] == 3 && arena[130] == 2 && arena[198] == 0xcc);
        for (int j = 0; j < 3; ++j)
            assert(arena[135 + j * 4] == modes[j]);
    }
    return 0;
}
