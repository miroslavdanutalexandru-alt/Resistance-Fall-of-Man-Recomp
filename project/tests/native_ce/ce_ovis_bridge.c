#define cellOvisGetOverlayTableSize r1_unused_ovis_out_parameter
#include "../../../ps3recomp/libs/misc/cellOvis.h"
#undef cellOvisGetOverlayTableSize
#include "ppu_memory.h"

/* The generated registration table still references five synthetic exports.
 * The actual size query goes directly to CE: its NID returns the size and
 * does not supply an output address or require an init call. */
extern s32 cellOvisInitializeOverlayTable(u32 table, u32 elf);
extern void cellOvisInvalidateOverlappedSegments(u32 first, u32 count);
static u32 next_handle;

s32 cellOvisInit(void)
{
    if (next_handle) return (s32)CELL_OVIS_ERROR_ALREADY_INITIALIZED;
    next_handle = 1;
    return CELL_OK;
}

s32 cellOvisTerm(void)
{
    next_handle = 0;
    return CELL_OK;
}

s32 cellOvisCreateOverlay(const void* table, u32 size, CellOvisHandle* handle)
{
    (void)size;
    if (!next_handle) return (s32)CELL_OVIS_ERROR_NOT_INITIALIZED;
    if (!handle) return (s32)CELL_OVIS_ERROR_INVALID_ARGUMENT;
    s32 status = cellOvisInitializeOverlayTable((u32)(uintptr_t)table, 0);
    if (status == CELL_OK) vm_write32((u32)(uintptr_t)handle, next_handle++);
    return status;
}

s32 cellOvisInvalidateOverlay(CellOvisHandle handle)
{
    (void)handle;
    if (!next_handle) return (s32)CELL_OVIS_ERROR_NOT_INITIALIZED;
    cellOvisInvalidateOverlappedSegments(0, 0);
    return CELL_OK;
}

s32 cellOvisDestroyOverlay(CellOvisHandle handle)
{
    return cellOvisInvalidateOverlay(handle);
}
