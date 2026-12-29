#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Neither offline fixture has a PPU file reader. Reject any guest read. */
struct ppu_context;
int fs_bad_read_buf(struct ppu_context* ctx, const char* kind, int fd, uint32_t buf, uint64_t len)
{
    return 1;
}

#ifdef R1_VFS_FIXTURE
uint8_t* vm_base;
uint32_t ppu_vm_size;
int vm_commit_reserved(void* p, uint64_t n) { return 0; }
void vm_watch_touch(uint32_t ea, uint32_t len) {}

extern int ps3_vfs_open_is_read_only(uint32_t flags);
extern void sys_fs_translate_path(const char*, char*, int);
extern void sys_fs_translate_path_read(const char*, char*, int);
extern void (*volatile g_vfs_override_hook)(char*, size_t, int);

static unsigned reads, writes;
static void mod(char* path, size_t cap, int writing)
{
    if (writing) {
        ++writes;
    } else {
        ++reads;
        snprintf(path, cap, "read-only-mod");
    }
}

int main(void)
{
    const uint32_t mutating[] = {1, 2, 3, 0x40, 0x80, 0x100, 0x200, 0x400, 0x2000};
    if (!ps3_vfs_open_is_read_only(0)) return 1;
    for (unsigned i = 0; i < sizeof mutating / sizeof *mutating; ++i)
        if (ps3_vfs_open_is_read_only(mutating[i])) return 2;

    char path[1024];
    const char* guest = "/dev_bdvd/PS3_GAME/USRDIR/fixture.bin";
    g_vfs_override_hook = mod;
    sys_fs_translate_path_read(guest, path, sizeof path);
    if (reads != 1 || writes || strcmp(path, "read-only-mod")) return 3;
    sys_fs_translate_path(guest, path, sizeof path);
    if (reads != 1 || writes != 1 || !strstr(path, "fixture.bin")) return 4;
    return 0;
}
#endif
