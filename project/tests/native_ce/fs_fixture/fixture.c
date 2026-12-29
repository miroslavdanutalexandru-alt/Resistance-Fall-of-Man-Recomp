#include "cellFs.h"
#include <stdio.h>
#include <string.h>

static uint8_t memory[65536];
uint8_t *vm_base = memory;
uint32_t ppu_vm_size = sizeof memory;
void (*volatile g_ps3_guest_access_hook)(const void *, size_t);
unsigned int ppu_prof_resolve_host(void *ra) { return 0; }

/* No VM watches or concurrent PPU/SPU reservations in this process. */
uint32_t g_ww_lo, g_ww_hi;
int g_resv_store_active;
void vm_watch_touch(uint32_t ea, uint32_t len) {}
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) {}
int spu_coh_is_reserved(uint32_t addr) { return 0; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
void spu_coh_notify_write(uint32_t addr) {}
void ppu_resv_break_store(uint64_t ea) {}

/* The private mount has no alternate disc layout. */
void ps3_vfs_ps3game_fallback(char *path, size_t cap) {}
void ps3_vfs_ps3game_fallback_ex(char *path, size_t cap, int reading) {}
int ps3_vfs_open_is_read_only(uint32_t flags) { return flags == CELL_FS_O_RDONLY; }

enum { PATH_EA = 0x100, FD_EA = 0x500, RESULT_EA = 0x508, DATA_EA = 0x1000 };
#define RESULT ((u64 *)(uintptr_t)RESULT_EA)
#define DATA ((void *)(uintptr_t)DATA_EA)
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static s32 open_file(const char *path)
{
    strcpy((char *)memory + PATH_EA, path);
    return cellFsOpen((const char *)(uintptr_t)PATH_EA, CELL_FS_O_RDONLY,
                      (CellFsFd *)(uintptr_t)FD_EA, NULL, 0);
}

static u64 result(void)
{
    u64 value;
    memcpy(&value, memory + RESULT_EA, sizeof value);
    return __builtin_bswap64(value);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    cellfs_add_path_mapping("/dev_hdd1/", argv[1]);
    CHECK(open_file("/dev_hdd1/missing.bin") == (s32)CELL_ENOENT);
    CHECK(open_file("/dev_hdd1/sample.bin") == CELL_OK);
    uint32_t raw;
    memcpy(&raw, memory + FD_EA, sizeof raw);
    CellFsFd fd = __builtin_bswap32(raw);
    CHECK(cellFsRead(fd, DATA, 3, RESULT) == CELL_OK);
    CHECK(result() == 3 && !memcmp(memory + DATA_EA, "\x00\xff\x1a", 3));
    CHECK(cellFsLseek(fd, -2, CELL_FS_SEEK_CUR, RESULT) == CELL_OK && result() == 1);
    CHECK(cellFsLseek(fd, 3, CELL_FS_SEEK_SET, RESULT) == CELL_OK && result() == 3);
    CHECK(cellFsRead(fd, DATA, 2, RESULT) == CELL_OK);
    CHECK(result() == 2 && !memcmp(memory + DATA_EA, "\r\n", 2));
    CHECK(cellFsLseek(fd, -1, CELL_FS_SEEK_END, RESULT) == CELL_OK && result() == 5);
    memset(memory + DATA_EA, 0xa5, 8);
    CHECK(cellFsRead(fd, DATA, 8, RESULT) == CELL_OK);
    CHECK(result() == 1 && memory[DATA_EA] == 0x42 && memory[DATA_EA + 1] == 0xa5);
    CHECK(cellFsRead(fd, DATA, 8, RESULT) == CELL_OK && result() == 0);
    CHECK(cellFsClose(fd) == CELL_OK);
    CHECK(cellFsRead(fd, DATA, 1, RESULT) == (s32)CELL_EBADF);
    CHECK(cellFsLseek(fd, 0, CELL_FS_SEEK_SET, RESULT) == (s32)CELL_EBADF);
    puts("PASS binary read, CUR/SET/END, short read, EOF, ENOENT, closed-fd EBADF");
    return 0;
}
