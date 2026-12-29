function(r1_ce_clock output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(out "${CMAKE_CURRENT_BINARY_DIR}/ce_clock")
    set(ce "${R1_CE_ROOT}")
    foreach(root IN ITEMS sdk ce)
        set(rtc_path "${${root}}/libs/system/cellRtc.c")
        set(ms_path "${${root}}/runtime/milestone.c")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rtc_path}" "${ms_path}")
        file(READ "${rtc_path}" ${root}_rtc)
        file(READ "${ms_path}" ${root}_ms)
    endforeach()

    # Retain CE's calendar conversions and RTC-specific errors, but use the
    # title VM for guest writes. Its error_codes.h predates the RTC range.
    r1_hook(ce_rtc "#include \"cellRtc.h\""
        "#include \"${R1_CE_ROOT}/libs/system/cellRtc.h\"
#ifndef CELL_ERROR_BASE_RTC
#define CELL_ERROR_BASE_RTC 0x80010600
#endif")
    r1_hook(ce_rtc "../../runtime/ppu/ppu_memory.h" "${sdk}/runtime/ppu/ppu_memory.h")

    # Take only the benchmark helpers and early return from the title.
    set(entry "static u64 get_host_time_usec(void)\n{\n")
    string(FIND "${sdk_rtc}" "int port_bench_fixed_clock(void)" start)
    string(FIND "${sdk_rtc}" "#ifdef _WIN32\n    struct _timeb tb;" stop)
    if(start LESS 0 OR stop LESS_EQUAL start)
        message(FATAL_ERROR "Missing R1 benchmark clock section")
    endif()
    math(EXPR size "${stop} - ${start}")
    string(SUBSTRING "${sdk_rtc}" ${start} ${size} clock)
    r1_hook(ce_rtc "${entry}" "${clock}")

    # Guest fast exit bypasses CRT atexit; use R1's shared LIFO registry.
    string(FIND "${sdk_ms}" "#define EXIT_HOOK_MAX " start)
    if(start LESS 0)
        message(FATAL_ERROR "Missing R1 exit hook registry")
    endif()
    string(SUBSTRING "${sdk_ms}" ${start} -1 registry)
    r1_hook(ce_ms "atexit(ps3_ms_dump);" "ps3_exit_hook_register(ps3_ms_dump);")
    file(CONFIGURE OUTPUT "${out}/cellRtc.c" CONTENT "@ce_rtc@" @ONLY)
    file(CONFIGURE OUTPUT "${out}/milestone.c" CONTENT "@ce_ms@\n@registry@" @ONLY)
    set(${output} "${out}/cellRtc.c" "${out}/milestone.c" PARENT_SCOPE)
endfunction()
