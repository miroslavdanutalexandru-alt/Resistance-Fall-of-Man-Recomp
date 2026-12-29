#include "misc/cellPhotoImport.h"
#include "system/cellSysutil.h"
#include "system/cellSysutilNpEula.h"
#include "misc/cellOvis.h"
#include <string.h>

static unsigned queued;
static u32 descriptor;
static u64 arguments[8];

int ps3_netctl_online(void) { return 0; }
int np_psnr_enabled(void) { return 0; }

s32 cellSysutilQueueGuestCallbackArgs(u32 opd, const u64 args[8])
{
    ++queued;
    descriptor = opd;
    memcpy(arguments, args, sizeof(arguments));
    return CELL_OK;
}

int main(void)
{
    const s32 unsupported = (s32)CELL_PHOTO_IMPORT_ERROR_NOT_SUPPORTED;
    const u64 expected[8] = {(u64)(s64)unsupported, 0, 0x81500000u};
    if (cellPhotoImportInit() != CELL_OK ||
        cellPhotoImportStart(NULL, NULL) != unsupported || queued)
        return 1;
    if (cellPhotoImportStart((CellPhotoImportCallback)(uintptr_t)0x12000,
                             (void*)(uintptr_t)expected[2]) != unsupported)
        return 2;
    if (queued != 1 || descriptor != 0x12000 || memcmp(arguments, expected, sizeof(expected)))
        return 3;
    if (cellPhotoImportEnd() != CELL_OK) return 4;
    if (sceNpEulaCheckEulaStatus(1, 0, 0, 0x14000, 42) != CELL_OK || queued != 1)
        return 5;
    ps3_np_eula_tick();
    ps3_np_eula_tick();
    if (queued != 2 || descriptor != 0x14000 || arguments[0] != SCE_NP_EULA_ERROR ||
        arguments[1] != SCE_NP_EULA_ERROR_UNKNOWN || arguments[3] != 42)
        return 6;
    return cellOvisGetOverlayTableSize(0x10000) != 0;
}
