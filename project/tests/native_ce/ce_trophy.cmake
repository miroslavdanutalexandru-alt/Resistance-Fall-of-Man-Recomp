function(r1_ce_trophy output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(network "${R1_CE_ROOT}/libs/network")
    set(src "${network}/sceNpTrophy.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
    file(READ "${src}" body)
    # R1 callers allocate smaller details buffers and compare SDK error codes.
    r1_hook(body "\"sceNpTrophy.h\"" "\"${sdk}/libs/network/sceNpTrophy.h\"")
    r1_hook(body "../system/cellSysutil.h" "${sdk}/libs/system/cellSysutil.h")
    r1_hook(body "../../runtime/ppu/ppu_memory.h" "${sdk}/runtime/ppu/ppu_memory.h")
    r1_hook(body "../guest_struct.h" "${sdk}/libs/guest_struct.h")
    r1_hook(body "c->u.at[trophyId] * 1000000ULL + RTC_UNIX_EPOCH" "c->u.at[trophyId]")
    foreach(code INVALID_NP_COMM_ID INVALID_TROPHY_ID NOT_SUPPORTED)
        r1_hook(body "SCE_NP_TROPHY_ERROR_${code}" "SCE_NP_TROPHY_ERROR_INVALID_ARGUMENT")
    endforeach()
    foreach(code LOCKED HIDDEN UNKNOWN_FILE)
        r1_hook(body "SCE_NP_TROPHY_ERROR_${code}" "SCE_NP_TROPHY_ERROR_NOT_FOUND")
    endforeach()
    r1_hook(body "SCE_NP_TROPHY_ERROR_UNKNOWN_HANDLE" "SCE_NP_TROPHY_ERROR_INVALID_HANDLE")
    r1_hook(body "SCE_NP_TROPHY_ERROR_CANNOT_UNLOCK_PLATINUM" "SCE_NP_TROPHY_ERROR_PLATINUM_CANNOT_UNLOCK")

    # R1 queues just the terminal callback; its sysutil queue cannot hold the
    # whole CE progression when the guest registers on the polling thread.
    string(FIND "${body}" "    /* The processing events," first)
    string(FIND "${body}" "    const char* pv = getenv" last)
    if(first LESS 0 OR last LESS_EQUAL first)
        message(FATAL_ERROR "Missing CE trophy registration sequence")
    endif()
    string(SUBSTRING "${body}" 0 ${first} before)
    string(SUBSTRING "${body}" ${last} -1 after)
    set(body "${before}")
    string(APPEND body [=[
    const u64 completion[8] = {(u32)context, SCE_NP_TROPHY_STATUS_PROCESSING_COMPLETE,
                               0, 0, arg, 0, 0, 0};
    if (cellSysutilQueueGuestCallbackArgs(statusCb, completion) != CELL_OK) {
        s_contexts[context].registered = 0;
        return SCE_NP_TROPHY_ERROR_OUT_OF_MEMORY;
    }

]=] "${after}")

    # Keep R1's unsuffixed communication ID and legacy JSON envelope.
    r1_hook(body "c->commId = *commId_h;" [=[c->commId = *commId_h;
            c->commId.term = 0;]=])
    r1_hook(body "trophy_unlocks_save(filepath, &ctx->u, ctx->name)"
        "trophy_unlocks_save(filepath, &ctx->u, NULL)")
    r1_hook(body "static int s_trophy_initialized = 0;" [=[
static int s_trophy_initialized = 0;
extern s32 ps3_sysutil_language(void);
int (*volatile g_trophy_unlock_hook)(const char*, int, const u8*, u32);
volatile int g_trophy_unlocks_blocked;
_Static_assert(TROPHY_PACK_MAX == SCE_NP_TROPHY_MAX_NUM_TROPHIES, "R1 trophy flags");
]=])
    r1_hook(body "    /* Unlock the trophy, and the platinum it completes */" [=[
    if (g_trophy_unlocks_blocked) {
        TROPHY_UNLOCK();
        if (platinumId)
            vm_write32(GUEST_EA(platinumId), (u32)SCE_NP_TROPHY_INVALID_TROPHY_ID);
        return CELL_OK;
    }
]=])
    r1_hook(body "    const s32 plat = trophy_platinum_earned(c, trophyId);" [=[
    int (*hook)(const char*, int, const u8*, u32) = g_trophy_unlock_hook;
    s32 plat;
    if (hook) {
        trophy_save(c);
        plat = hook(c->commId.data, trophyId, c->u.unlocked, c->total_trophies);
        if (plat < 0 || (u32)plat >= c->total_trophies || c->u.unlocked[plat])
            plat = SCE_NP_TROPHY_INVALID_TROPHY_ID;
    } else {
        plat = trophy_platinum_earned(c, trophyId);
    }]=])
    r1_hook(body "        c->u.at[plat] = now;
    }
    trophy_save(c);" "        c->u.at[plat] = now;
    }
    if (!hook || plat >= 0) trophy_save(c);")
    set(path "${CMAKE_CURRENT_BINARY_DIR}/ce_trophy/sceNpTrophy.c")
    file(CONFIGURE OUTPUT "${path}" CONTENT "@body@" @ONLY)
    set(units "${path}" "${network}/trophy_pack.c")
    set_property(SOURCE ${units} TARGET_DIRECTORY ps3recomp_runtime PROPERTY
        INCLUDE_DIRECTORIES "${network}" "${sdk}/include")
    set(${output} "${units}" PARENT_SCOPE)
endfunction()
