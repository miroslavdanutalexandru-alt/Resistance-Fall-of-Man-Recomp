/* Same fixed host snapshots through both real GetData serializers, without
 * polling physical devices or starting the title. */
#include PAD_IMPL

static uint8_t memory[512];
uint8_t* vm_base = memory;
int g_spu_coh_armed, g_resv_store_active, g_resv_open_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { abort(); }
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) { abort(); }
volatile unsigned long long g_port_play_ms;
int osk_native_win32_input_active(void) { return 0; }
int spu_coh_is_reserved(uint32_t addr) { return 0; }
void spu_coh_notify_write(uint32_t addr) { abort(); }
void spu_lockline_lock(void) { abort(); }
void spu_lockline_unlock(void) { abort(); }
u32 cellGcm_flip_request_count(void) { return 0; }
unsigned long long ps3_ms_now(void) { return 1; }

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    FILE* f = fopen(argv[1], "wb");
    if (!f) return 2;
    s_pad_initialized = s_max_connect = 1;
    PadHostState* h = &s_host_state[0];
    h->connected = 1;
    h->buttons = CELL_PAD_CTRL_CROSS | CELL_PAD_CTRL_UP | CELL_PAD_CTRL_R2;
    h->press_cross = h->press_up = 255;
    h->trigger_r2 = 173;
    h->analog_lx = 0; h->analog_ly = 255;
    h->analog_rx = 173; h->analog_ry = 82;
    const u32 modes[] = {0, CELL_PAD_SETTING_PRESS_ON,
                         CELL_PAD_SETTING_PRESS_ON | CELL_PAD_SETTING_SENSOR_ON};
    for (int i = 0; i < 3; ++i) {
        s_port_setting[0] = modes[i];
        s_data_fresh[0] = 1;
        for (int drain = 0; drain <= 1; ++drain) {
            memset(memory, 0xcc, sizeof memory);
            if (cellPadGetData(0, (CellPadData*)(uintptr_t)64)) return 3;
            unsigned length = i == 0 ? 8 : i == 1 ? 20 : 24;
#ifdef PAD_LEGACY_LENGTHS
            if (i) length += 4;
#endif
            if (vm_read32(64) != (drain ? 0 : length) ||
                vm_read16(68) || vm_read16(70) != (0x70 | (length / 2))) return 4;
            if (!drain && (vm_read16(72) != 16 || vm_read16(74) != 66 ||
                           vm_read16(76) != 173 || vm_read16(82) != 255)) return 5;
            /* Header lengths differ intentionally; compare the remaining payload. */
            if (fwrite(memory + 72, 124, 1, f) != 1) return 6;
        }
    }
    return fclose(f) != 0;
}
