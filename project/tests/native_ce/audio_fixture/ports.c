// run.py prepends the implementation's own port functions and state.
#include <assert.h>

uint8_t *vm_base;
uint32_t ppu_vm_size;
// This private arena has no protected pages or texture tracking.
int vm_commit_reserved(void *p, uint64_t n)
{
    return VirtualAlloc(p, n, MEM_COMMIT, PAGE_READWRITE) != NULL;
}

// Single thread, no write watch or guest CPU reservations.
uint32_t g_ww_lo, g_ww_hi;
int g_resv_store_active, g_spu_coh_armed;
int spu_coh_is_reserved(uint32_t addr) { return 0; }
void spu_lockline_lock(void) { abort(); }
void spu_lockline_unlock(void) { abort(); }
void spu_coh_notify_write(uint32_t addr) { abort(); }
void ppu_resv_break_store(uint64_t ea) { abort(); }
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) { abort(); }

enum { PARAM = 0x10000, NUM = 0x10020, CFG = 0x10030, TAG = 0x10050 };

static s32 open_port(unsigned channels, unsigned blocks)
{
    vm_write64(PARAM, channels);
    vm_write64(PARAM + 8, blocks);
    vm_write64(PARAM + 16, 0x1000);  // INITLEVEL
    vm_write32(PARAM + 24, 0x3e800000);  // 0.25f
    vm_write32(NUM, UINT32_MAX);
    return cellAudioPortOpen((CellAudioPortParam *)PARAM, (u32 *)NUM);
}

static void exercise(unsigned channels, unsigned blocks)
{
    assert(open_port(channels, blocks) == CELL_OK && vm_read32(NUM) == 0);
    assert(cellAudioGetPortConfig(0, (CellAudioPortConfig *)CFG) == CELL_OK);
    u32 index = vm_read32(CFG), size = vm_read32(CFG + 24), data = vm_read32(CFG + 28);
    assert(vm_read32(CFG + 4) == CELL_AUDIO_STATUS_READY);
    assert(vm_read64(CFG + 8) == channels && vm_read64(CFG + 16) == blocks);
    assert(size == channels * blocks * 256 * sizeof(float));
    assert(data == VM_AUDIO_BASE && index == data + 0x100000 && vm_read64(index) == 0);
    printf("PORT %u/%u ", channels, blocks);
    for (int i = 0; i < 32; ++i) printf("%02x", vm_base[CFG + i]);
    printf(" attr=%llx level=%.2f\n", (unsigned long long)s_ports[0].param.attr,
           s_ports[0].param.level);
    assert(cellAudioPortStart(0) == CELL_OK);
    assert(cellAudioPortStart(0) == CELL_AUDIO_ERROR_PORT_ALREADY_RUN);
    assert(cellAudioGetPortConfig(0, (CellAudioPortConfig *)CFG) == CELL_OK);
    assert(vm_read32(CFG + 4) == CELL_AUDIO_STATUS_RUN);
    s_ports[0].read_index = blocks - 1;  // simulate the cursor, not a mixer tick
    assert(cellAudioGetPortBlockTag(0, 0, (u64 *)TAG) == CELL_OK && vm_read64(TAG) == blocks);
    assert(cellAudioGetPortBlockTag(0, blocks, (u64 *)TAG) == CELL_AUDIO_ERROR_PARAM);
    assert(cellAudioPortStop(0) == CELL_OK);
    memset(vm_base + data, 0x55, size);
    vm_write64(index, 7);
    assert(cellAudioPortClose(0) == CELL_OK);
    assert(open_port(channels, blocks) == CELL_OK && vm_read32(NUM) == 0);
    assert(vm_read64(index) == 0);
    for (u32 i = 0; i < size; ++i) assert(vm_base[data + i] == 0);
    assert(cellAudioPortClose(0) == CELL_OK);
}

int main(void)
{
    vm_base = VirtualAlloc(NULL, (size_t)1 << 32, MEM_RESERVE, PAGE_NOACCESS);
    assert(vm_base && vm_commit(PARAM, 0x10000) == CELL_OK);
    mutex_init(&s_audio_mutex);
    s_audio_initialized = 1;  // never call cellAudioInit: no device or thread
    assert(open_port(6, 8) == CELL_AUDIO_ERROR_PARAM && vm_read32(NUM) == UINT32_MAX);
    exercise(2, 8);
    exercise(8, 32);
    mutex_destroy(&s_audio_mutex);
    VirtualFree(vm_base, 0, MEM_RELEASE);
    return 0;
}
