function(r1_timer_section source first last output)
    string(FIND "${${source}}" "${first}" start)
    string(FIND "${${source}}" "${last}" stop)
    if(start LESS 0 OR stop LESS_EQUAL start)
        message(FATAL_ERROR "Missing ${source} timer section: ${first} ... ${last}")
    endif()
    math(EXPR size "${stop} - ${start}")
    string(SUBSTRING "${${source}}" ${start} ${size} section)
    set(${output} "${section}" PARENT_SCOPE)
endfunction()

function(r1_ce_timer output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(ce "${R1_CE_ROOT}")
    foreach(root IN ITEMS sdk ce)
        set(path "${${root}}/runtime/syscalls/sys_timer.c")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
        file(READ "${path}" ${root}_timer)
    endforeach()

    # native_ce_clock already owns CE's pause, frame-cap and boot clock symbols.
    # Keep R1's first-use TSC/QPC origin shared with ppu_sysprx and audio.
    set(end "static void write_be32(")
    r1_timer_section(ce_timer " * PS3_CLOCK_STEP_CAP=<ms>" "${end}" clocks)
    r1_timer_section(sdk_timer " * PPU timebase (mftb/mftbu)" "${end}" title_clocks)
    r1_hook(ce_timer "${clocks}" "${title_clocks}")

    # Keep the title's fixed benchmark and normal QPC answers, not CE wall time.
    r1_timer_section(ce_timer " * sys_time_get_current_time\n" "/* LV2 144:" wall)
    r1_hook(ce_timer "${wall}" " * Guest time and timezone\n */\n")
    set(end "int64_t sys_time_get_timebase_frequency(")
    r1_timer_section(ce_timer "int64_t sys_time_get_current_time(" "${end}" current)
    r1_timer_section(sdk_timer "int64_t sys_time_get_current_time(" "${end}" title_current)
    r1_hook(ce_timer "${current}" "${title_current}")

    # Preserve the cache opt-out without replacing CE's scheduler notifications,
    # sleep hooks, short waits or periodic queue delivery.
    r1_timer_section(ce_timer "static __declspec(thread) HANDLE timer = NULL;" "/* PS3_USLEEP_LOG" cache)
    r1_timer_section(sdk_timer "static volatile int s_tcache" "LARGE_INTEGER due;" title_cache)
    r1_hook(ce_timer "${cache}" "${title_cache}")
    if(pin STREQUAL ce_admit_pin)
        # CE main wraps the plain wait in its PS3_USLEEP_POLL slice loop.
        set(wait_end "WaitForSingleObject(timer, INFINITE);\n            }\n            if (ul > 0)")
        set(wait_close "WaitForSingleObject(timer, INFINITE);\n            }\n            if (!s_tcache) CloseHandle(timer);\n            if (ul > 0)")
    else()
        set(wait_end "WaitForSingleObject(timer, INFINITE);\n            if (ul > 0)")
        set(wait_close "WaitForSingleObject(timer, INFINITE);\n            if (!s_tcache) CloseHandle(timer);\n            if (ul > 0)")
    endif()
    r1_hook(ce_timer "${wait_end}" "${wait_close}")

    if(WIN32)
        r1_hook(ce_timer "WaitForSingleObject(t->thread_handle, 3000);"
            "if (WaitForSingleObject(t->thread_handle, R1_TIMER_JOIN_MS) != WAIT_OBJECT_0)
                return (int64_t)(int32_t)CELL_EBUSY;")
        r1_hook(ce_timer "    /* Stop if running */\n    if (t->running) {"
            "    /* A timed-out stop still owns the thread and event. */
    if (t->running || t->thread_handle) {")
        r1_hook(ce_timer "    if (!t->running)\n        return CELL_OK;"
            "    if (!t->running && !t->thread_handle)\n        return CELL_OK;")
        r1_hook(ce_timer "    if (t->running)\n        return (int64_t)(int32_t)CELL_EBUSY;"
            "    if (t->running || t->thread_handle)\n        return (int64_t)(int32_t)CELL_EBUSY;")
        string(PREPEND ce_timer "#ifndef R1_TIMER_JOIN_MS\n#define R1_TIMER_JOIN_MS 3000\n#endif\n")
    endif()
    set(unit "${CMAKE_CURRENT_BINARY_DIR}/ce_timer/sys_timer.c")
    file(CONFIGURE OUTPUT "${unit}" CONTENT "@ce_timer@" @ONLY)
    set_property(SOURCE "${unit}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
        INCLUDE_DIRECTORIES "${ce}/runtime/syscalls" "${ce}/include")
    set_property(SOURCE "${unit}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
        COMPILE_DEFINITIONS g_ps3_ft=r1_ce_ps3_ft)
    set(${output} "${unit}" PARENT_SCOPE)
endfunction()
