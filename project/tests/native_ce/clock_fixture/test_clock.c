#include "cellRtc.h"
#include "ps3emu/milestone.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>

int port_bench_fixed_clock(void);
static uint64_t ram[8];
uint8_t *vm_base = (uint8_t *)ram;
int g_resv_store_active;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
uint32_t g_ww_lo, g_ww_hi;
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) { abort(); }
int spu_coh_is_reserved(uint32_t addr) { return 0; }
void spu_lockline_lock(void) { abort(); }
void spu_lockline_unlock(void) { abort(); }
void spu_coh_notify_write(uint32_t addr) { abort(); }

static int order;
static void first(void) { order = order * 10 + 1; }
static void second(void) { order = order * 10 + 2; }

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    int fixed = strcmp(argv[1], "fixed") == 0;
    if (port_bench_fixed_clock() != fixed) return 2;
    if ((uint32_t)cellRtcGetCurrentTick(NULL) != 0x80010602u) return 3;
    CellRtcTick *tick = (CellRtcTick *)(uintptr_t)8;
    time_t now = time(NULL);
    if (cellRtcGetCurrentTick(tick)) return 4;
    uint64_t start = _byteswap_uint64(ram[1]);
    uint64_t epoch = (CELL_RTC_UNIX_EPOCH_OFFSET + (fixed ? 1275350400 : now)) * 1000000ULL;
    if (start < epoch || start - epoch > 2000000) return 5;
    Sleep(20);
    if (cellRtcGetCurrentTick(tick) || _byteswap_uint64(ram[1]) <= start) return 6;

    ps3_ms_kv("clock", 1);
    ps3_exit_hook_register(first);
    ps3_exit_hook_register(second);
    ps3_exit_hooks_run();
    ps3_exit_hooks_run();
    if (order != 21) return 7;
    FILE *log = fopen(getenv("PS3_MILESTONE_OUT"), "r");
    if (!log) return 8;
    char line[256];
    while (fgets(line, sizeof(line), log))
        if (!strcmp(line, "# end\n")) return 0;
    return 9;
}
