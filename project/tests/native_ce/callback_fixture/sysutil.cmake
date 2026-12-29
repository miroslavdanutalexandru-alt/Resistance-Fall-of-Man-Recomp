function(r1_fence_sysutil variable)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../source_hook.cmake")
    set(code "${${variable}}")
    set(caller "ps3_guest_caller_fn g_ps3_guest_caller = NULL;")
    r1_hook(code "${caller}" "${caller}
#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/callback_fence.h\"
static callback_fence r1_sysutil = { .epoch = 1, .open = TRUE };
static void r1_dispatch(u32 opd, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h)
{
    callback_ticket ticket = callback_enter(&r1_sysutil, 1, CB_SYSUTIL, opd);
    if (!ticket.serial) return;
    g_ps3_guest_caller(opd, a, b, c, d, e, f, g, h);
    callback_leave(&r1_sysutil, ticket);
}")
    r1_hook(code "g_ps3_guest_caller(item->opd," "r1_dispatch(item->opd,")
    r1_hook(code "g_ps3_guest_caller(s_callbacks[e.slot].guest_opd,"
        "r1_dispatch(s_callbacks[e.slot].guest_opd,")
    foreach(name IN ITEMS QueueEvent QueueGuestCallbackArgs RegisterCallback UnregisterCallback CheckCallback)
        if(name STREQUAL "QueueEvent")
            set(type "void")
            set(decl "int slot, uint32_t status, uint32_t param")
            set(args "slot, status, param")
            set(deny "return;")
            set(save "")
            set(result "")
        else()
            set(type "s32")
            set(deny "return CELL_OK;")
            set(save "s32 rc = ")
            set(result "return rc;")
            if(name STREQUAL "QueueGuestCallbackArgs")
                set(decl "u32 opd, const u64 args[8]")
                set(args "opd, args")
            elseif(name STREQUAL "RegisterCallback")
                set(decl "s32 slot, CellSysutilCallback func, void* userdata")
                set(args "slot, func, userdata")
            elseif(name STREQUAL "UnregisterCallback")
                set(decl "s32 slot")
                set(args "slot")
            else()
                set(decl "void")
                set(args "")
            endif()
        endif()
        set(signature "${type} cellSysutil${name}(${decl})")
        r1_hook(code "${signature}\n{" "static ${type} r1_${name}(${decl});
${signature}
{
    callback_ticket ticket = callback_enter(&r1_sysutil, 1, CB_SYSUTIL, 0);
    if (!ticket.serial) ${deny}
    ${save}r1_${name}(${args});
    callback_leave(&r1_sysutil, ticket);
    ${result}
}
static ${type} r1_${name}(${decl})
{")
    endforeach()
    string(APPEND code "\n#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/sysutil_stop.inc\"\n")
    set(${variable} "${code}" PARENT_SCOPE)
endfunction()
