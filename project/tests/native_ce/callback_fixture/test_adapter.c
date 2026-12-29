#include "callback_fence.h"

/* Synthetic C dispatch boundary, including the rejected-work path. */
BOOL test_dispatch(callback_fence* fence, uint64_t epoch, enum callback_source source,
                   uint32_t tag, void (*body)(void*), void* context)
{
    callback_ticket ticket = callback_enter(fence, epoch, source, tag);
    if (!ticket.serial) return FALSE;
    body(context);
    return callback_leave(fence, ticket);
}
