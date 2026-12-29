function(r1_ce_threads output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(out "${CMAKE_CURRENT_BINARY_DIR}/ce_threads")
    set(ce "${R1_CE_ROOT}/runtime/syscalls")
    set(title "${sdk}/runtime/syscalls")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${ce}/sys_ppu_thread.c" "${ce}/sys_ppu_thread.h" "${title}/sys_ppu_thread.c")
    file(READ "${ce}/sys_ppu_thread.c" threads)
    file(READ "${ce}/sys_ppu_thread.h" header)
    file(READ "${title}/sys_ppu_thread.c" host)

    # Keep R1's VSCR reset policy while using CE's dispatch table.
    r1_hook(header "\"../" "\"${title}/../")
    r1_hook(header "#include \"lv2_syscall_table.h\""
        "#include \"${sdk}/runtime/ppu/ppu_context.h\"\n#include \"${ce}/lv2_syscall_table.h\"")
    file(CONFIGURE OUTPUT "${out}/sys_ppu_thread.h" CONTENT "@header@" @ONLY)

    # Import only host policy and the profiler's name lookup, never a second table.
    string(FIND "${host}" "/* Host thread priority boosts" start)
    string(FIND "${host}" "/* ---------------------------------------------------------------------------\n * Globals" globals)
    string(FIND "${host}" "#ifdef _WIN32\n/* Resistance port: host thread id" lookup)
    string(FIND "${host}" "vm_stack_alloc        g_vm_stack_alloc;" end)
    if(start LESS 0 OR globals LESS_EQUAL start OR lookup LESS_EQUAL globals OR end LESS_EQUAL lookup)
        message(FATAL_ERROR "Missing R1 host thread policy")
    endif()
    math(EXPR length "${globals} - ${start}")
    string(SUBSTRING "${host}" ${start} ${length} policy)
    math(EXPR length "${end} - ${lookup}")
    string(SUBSTRING "${host}" ${lookup} ${length} profiler)
    set(table "ppu_thread_info       g_ppu_threads[PPU_THREAD_MAX];")
    r1_hook(threads "${table}" "#ifdef _WIN32\n${policy}${table}\n${profiler}")
    r1_hook(threads "    if (priority < 256)\n        SetThreadPriority(t->host_thread, THREAD_PRIORITY_ABOVE_NORMAL);"
        "    if (priority < 256 && ps3_host_prio_boost())
        SetThreadPriority(t->host_thread, priority < 100 ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_ABOVE_NORMAL);")

    # Slot 42 is EXIT in the title, not CE's ENOSYS. Keep both title entry points.
    r1_hook(threads "lv2_syscall_register(tbl, SYS_PPU_THREAD_EXIT,                sys_ppu_thread_exit);"
        "lv2_syscall_register(tbl, 41, sys_ppu_thread_create);")
    r1_hook(threads "lv2_syscall_register(tbl, 42,                                 sys_ppu_thread_enosys_stub);  /* the shared ENOSYS stub */"
        "lv2_syscall_register(tbl, 42, sys_ppu_thread_exit);")
    r1_hook(threads "        *addr = VM_STACK_BASE;"
        "        extern uint32_t g_ppu_main_stack_top;
        *addr = g_ppu_main_stack_top ? g_ppu_main_stack_top - VM_PPU_STACK_SIZE : VM_STACK_BASE;")

    file(CONFIGURE OUTPUT "${out}/sys_ppu_thread.c" CONTENT "@threads@" @ONLY)
    set(units "${out}/sys_ppu_thread.c" "${ce}/ppu_host_unwind.c")
    set_property(SOURCE ${units} TARGET_DIRECTORY ps3recomp_runtime PROPERTY INCLUDE_DIRECTORIES
        "${sdk}/include" "${ce}" "${R1_CE_ROOT}/include")
    set_property(SOURCE ${units} TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
        COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    set(${output} ${units} PARENT_SCOPE)
endfunction()
