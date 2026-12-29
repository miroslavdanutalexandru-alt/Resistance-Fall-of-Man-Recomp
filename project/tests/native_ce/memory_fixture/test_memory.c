#include "sys_memory.h"
#include <string.h>
#undef OUT

uint8_t* vm_base;
static uint32_t released;
void vm_watch_unarm(uint32_t addr, uint32_t size) { if (size) released = addr; }
uint32_t ppu_vm_size;
uint32_t ppu_hle_inject_base = 0x11000000;
static lv2_syscall_table table;
enum { OUT = 0x20000, MB = 0x100000, PAGE = 0x10000, TOTAL = 213 * MB };
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static uint64_t image_end(uint64_t addr, uint64_t end)
{
    if (addr < 0x10e00000 && end > 0x10000000) return 0x10e00000;
    if (addr < 0x40100000 && end > 0x40000000) return 0x40100000;
    return addr;
}

static uint32_t call(unsigned n, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    ppu_context ctx = {0};
    ctx.gpr[3] = a; ctx.gpr[4] = b; ctx.gpr[5] = c; ctx.gpr[6] = d;
    return (uint32_t)table.handlers[n](&ctx);
}

static uint32_t result(unsigned offset)
{
    const uint8_t* p = vm_base + OUT + offset;
    return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

int main(void)
{
    CHECK(vm_init() == CELL_OK);
    sys_memory_set_image_query(image_end);
    sys_memory_init(&table);
    CHECK(call(348, 1ull << 32, 0, OUT, 0) == CELL_EINVAL);
    CHECK(call(348, 2 * MB, 0x400, OUT, 0) == 0 && result(0) == 0x12000000);
    CHECK(call(324, OUT, MB, 0, 0) == 0);
    uint32_t cid = result(0);
    CHECK(call(350, PAGE, cid, 0x400, OUT) == 0 && result(0) == 0x10e00000);
    memset(vm_base + result(0), 0x55, MB);
    CHECK(call(350, PAGE, cid, 0, OUT) == CELL_ENOMEM);
    CHECK(call(325, cid, 0, 0, 0) == CELL_EBUSY);
    CHECK(call(352, OUT, 0, 0, 0) == 0 && result(4) == TOTAL - 3 * MB);
    CHECK(call(349, 0x10e00000, 0, 0, 0) == 0);
    CHECK(call(343, OUT, cid, 0, 0) == 0 && result(4) == MB);
    CHECK(call(350, MB, UINT32_MAX, 0, OUT) == 0 && result(0) == 0x10e00000);
    CHECK(released == 0x10e00000);
    CHECK(!vm_base[0x10e00000] && !vm_base[0x10efffff]);
    CHECK(call(325, cid, 0, 0, 0) == 0);
    CHECK(call(350, MB, cid, 0, OUT) == CELL_ESRCH);
    CHECK(call(324, OUT, TOTAL - 3 * MB, 0, 0) == 0);
    CHECK(call(348, 1, 0, OUT, 0) == CELL_ENOMEM);
    CHECK(call(350, 1, UINT32_MAX, 0, OUT) == CELL_ENOMEM);
    sys_memory_init(&table);
    ppu_hle_inject_base = 0x1e000000;
    CHECK(call(348, TOTAL, 0, OUT, 0) == CELL_ENOMEM);
    CHECK(call(352, OUT, 0, 0, 0) == 0 && result(4) == TOTAL);

    CHECK(call(330, 2 * MB, 0, MB, OUT) == 0 && result(0) == 0x40100000);
    uint32_t addr = 0;
    CHECK(sys_mmapper_search_map_address(0, 3 * MB, &addr) != 0);
    CHECK(sys_mmapper_search_map_address(0, MB, &addr) == 0 && addr == 0x40100000);
    vm_base[addr] = 1;
    CHECK(call(341, OUT, MB, 0, 0) == 0 && result(0) == 0x40300000);
    CHECK(call(331, addr, 0, 0, 0) == 0);
    CHECK(call(341, OUT, MB, 0, 0) == 0 && result(0) == addr && !vm_base[addr]);
    CHECK(call(331, addr, 0, 0, 0) == 0);
    CHECK(call(330, 2 * MB, 0, MB, OUT) == 0 && result(0) == addr);
    CHECK(call(332, 0, MB, 0, OUT) == 0);
    uint32_t id = result(0);
    CHECK(call(334, 0x40000000, id, 0, 0) != 0);
    CHECK(call(334, addr, id, 0, 0) == 0);
    CHECK(sys_mmapper_search_map_address(addr, MB, &addr) == 0 && addr == 0x40200000);
    CHECK(call(330, 0x51000000, 0, MB, OUT) == CELL_ENOMEM);
    vm_shutdown();
    return 0;
}
