#include "sceNpTrophy.h"
#include "ps3emu/guest_call.h"
#include "ppu_memory.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define RECORD "NPWR99999.json"
static u8 memory[65536];
u8* vm_base = memory;
s32 ps3_sysutil_language(void) { return 1; }
u32 ppu_vm_size = sizeof memory;
int g_resv_store_active;
u32 g_ww_lo, g_ww_hi;
const char* ppu_vfs_root;
void ppu_resv_break_store(u64 ea) { (void)ea; }
void ps3_ww_report_inline(u32 a, u64 v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(u32 a) { (void)a; return 0; }
void spu_coh_notify_write(u32 a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}

static int installed, queued, calls;
static void callback(u32 opd, u64 ctx, u64 status, u64 done, u64 total, u64 arg, u64 a, u64 b, u64 c)
{
    if (opd == 0x300 && ctx == 1 && status == 3 && arg == 42 && !done && !total && !a && !b && !c)
        ++installed;
}
ps3_guest_caller_fn g_ps3_guest_caller = callback;
s32 cellSysutilQueueGuestCallbackArgs(u32 opd, const u64 args[8])
{
    if (opd != 0x300 || args[0] != 1 || args[1] != 8 || args[4] != 42 || installed != queued + 1)
        return -1;
    ++queued;
    return CELL_OK;
}
extern int (*volatile g_trophy_unlock_hook)(const char*, int, const u8*, u32);
extern volatile int g_trophy_unlocks_blocked;
static int hook(const char* id, int trophy, const u8* flags, u32 count)
{
    ++calls;
    if (strcmp(id, "NPWR99999") || trophy != 34 || count != 128 || !flags[1] || !flags[34] || flags[0])
        return -1;
    return 0;
}

static int start(void)
{
    CHECK(sceNpTrophyInit(NULL, 0, 0, 0) == CELL_OK);
    CHECK(sceNpTrophyCreateContext((void*)0x200, (void*)0x100, NULL, 0) == CELL_OK);
    CHECK(sceNpTrophyCreateHandle((void*)0x204) == CELL_OK);
    CHECK(vm_read32(0x200) == 1 && vm_read32(0x204) == 1);
    CHECK(sceNpTrophyRegisterContext(1, 1, 0x300, 42, 0) == CELL_OK);
    return 0;
}

int main(void)
{
    FILE* fp = fopen(RECORD, "wb");
    CHECK(fp);
    fputs("{\n  \"trophies\": [\n    { \"id\": 1, \"timestamp\": 111 }\n  ]\n}\n", fp);
    CHECK(!fclose(fp));
    memcpy(memory + 0x100, "NPWR99999", 10);
    strcpy((char*)memory + 0x400, ".");
    sceNpTrophySetStoragePath((void*)0x400);
    g_trophy_unlock_hook = hook;
    CHECK(!start() && installed == 1 && queued == 1);
    g_trophy_unlocks_blocked = 1;
    CHECK(sceNpTrophyUnlockTrophy(1, 1, 35, (void*)0x208) == CELL_OK);
    CHECK(vm_read32(0x208) == UINT32_MAX && calls == 0);
    g_trophy_unlocks_blocked = 0;
    CHECK(sceNpTrophyUnlockTrophy(1, 1, 34, (void*)0x208) == CELL_OK);
    CHECK(vm_read32(0x208) == 0 && calls == 1);
    CHECK((u32)sceNpTrophyUnlockTrophy(1, 1, 34, NULL) == SCE_NP_TROPHY_ERROR_ALREADY_UNLOCKED);
    CHECK(sceNpTrophyTerm() == CELL_OK);
    CHECK(!start() && calls == 1 && installed == 2 && queued == 2);
    CHECK(sceNpTrophyGetTrophyUnlockState(1, 1, (void*)0x220, (void*)0x230) == CELL_OK);
    CHECK(vm_read32(0x220) == 3 && vm_read32(0x224) == 4 && vm_read32(0x230) == 128);
    memory[0x500 + sizeof(SceNpTrophyDetails)] = 0xab;
    CHECK(sceNpTrophyGetTrophyInfo(1, 1, 1, (void*)0x500, (void*)0x240) == CELL_OK);
    CHECK(memory[0x500 + sizeof(SceNpTrophyDetails)] == 0xab);
    CHECK(vm_read64(0x240) == 111 && vm_read32(0x248) == 1 && memory[0x24c] == 1);
    CHECK(sceNpTrophyTerm() == CELL_OK);
    CHECK(!remove(RECORD));
    return 0;
}
