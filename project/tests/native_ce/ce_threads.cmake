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
    if(pin STREQUAL ce_admit_pin)
        # CE main carries the same host policy helpers and pause flag; R1 adds
        # only the pause generation. Keep R1's tiers without PS3_PRIO_BOOST set.
        r1_hook(threads "${table}" "volatile long g_ps3_host_pause_gen = 0;\n${table}\n${profiler}")
        r1_hook(threads "s_old_tiers = e && *e ? 1 : 0;" "(void)e; s_old_tiers = 1;")
    else()
    r1_hook(threads "${table}" "#ifdef _WIN32\n${policy}${table}\n${profiler}")
    r1_hook(threads "    if (priority < 256)\n        SetThreadPriority(t->host_thread, THREAD_PRIORITY_ABOVE_NORMAL);"
        "    if (priority < 256 && ps3_host_prio_boost())
        SetThreadPriority(t->host_thread, priority < 100 ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_ABOVE_NORMAL);")
    endif()

    # Slot 42 is EXIT in the title, not CE's ENOSYS. Keep both title entry points.
    r1_hook(threads "lv2_syscall_register(tbl, SYS_PPU_THREAD_EXIT,                sys_ppu_thread_exit);"
        "lv2_syscall_register(tbl, 41, sys_ppu_thread_create);")
    r1_hook(threads "lv2_syscall_register(tbl, 42,                                 sys_ppu_thread_enosys_stub);  /* the shared ENOSYS stub */"
        "lv2_syscall_register(tbl, 42, sys_ppu_thread_exit);")
    r1_hook(threads "        *addr = VM_STACK_BASE;"
        "        extern uint32_t g_ppu_main_stack_top;
        *addr = g_ppu_main_stack_top ? g_ppu_main_stack_top - VM_PPU_STACK_SIZE : VM_STACK_BASE;")

    # A signalled finish event is not proof that the host epilogue is done.
    string(FIND "${threads}" "    WaitForSingleObject(t->finish_event, INFINITE);" join_start)
    string(FIND "${threads}" "after exit -- freeing the slot anyway" unsafe_join)
    if(join_start LESS 0 OR unsafe_join LESS_EQUAL join_start)
        message(FATAL_ERROR "CE PPU join contract changed; recheck the host completion guard")
    endif()
    string(SUBSTRING "${threads}" ${join_start} -1 tail)
    string(FIND "${tail}" "#else" join_size)
    if(join_size LESS 0)
        message(FATAL_ERROR "Missing PPU join platform boundary")
    endif()
    string(SUBSTRING "${tail}" 0 ${join_size} old_join)
    r1_hook(threads "${old_join}" [=[#ifndef R1_PPU_EPILOGUE_MS
#define R1_PPU_EPILOGUE_MS 5000
#endif
    DWORD waited = WaitForSingleObject(t->finish_event, INFINITE);
    if (waited == WAIT_OBJECT_0)
        waited = t->host_thread ? WaitForSingleObject(t->host_thread, R1_PPU_EPILOGUE_MS) : WAIT_FAILED;
    if (waited != WAIT_OBJECT_0) {
        fprintf(stderr, "[SYS] join tid=%llu host wait=%lu; retaining slot and stack\n",
                (unsigned long long)tid, (unsigned long)waited);
        table_lock();
        t->joining = 0;
        table_unlock();
        return (int64_t)(int32_t)CELL_EBUSY;
    }
]=])
    set(detach "    if (t->state == PPU_THREAD_STATE_FINISHED) {\n        /* Already finished, free it */")
    r1_hook(threads "${detach}" "    if (t->joining) {
        table_unlock();
        return (int64_t)(int32_t)CELL_EBUSY;
    }
${detach}")
    # Past proc_out the epilogue can no longer reclaim a newly detached slot.
    # It may still be signalling the event, so leave both handles for retry.
    set(late "        if (WaitForSingleObject(t->host_thread, 0) != WAIT_OBJECT_0) {\n            /* Not out of the thread procedure yet: its epilogue frees the slot. */")
    r1_hook(threads "${late}" "${late}
            if (t->proc_out) {
                table_unlock();
                return (int64_t)(int32_t)CELL_EBUSY;
            }")
    set(units "${out}/sys_ppu_thread.c" "${ce}/ppu_host_unwind.c")
    if(WIN32 AND "${ARGV1}" STREQUAL "TRACK_PPU")
        set(epoch_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/handoff_fixture")
        list(APPEND units "${epoch_dir}/ppu_epoch.cpp")
        r1_hook(threads "${table}" "${table}
#include \"${epoch_dir}/ppu_epoch.h\"
static r1_ppu_ticket tickets[PPU_THREAD_MAX];")
        set(allocate "    /* Allocate guest stack */\n    uint32_t stack_addr = stack_take(stack_size);")
        r1_hook(threads "${allocate}" "    tickets[slot] = r1_ppu_reserve((uint32_t)entry);
    if (!tickets[slot].id) {
        table_unlock();
        return (int64_t)(int32_t)CELL_EAGAIN;
    }
${allocate}")
        set(no_stack "    if (stack_addr == 0) {\n        table_unlock();")
        r1_hook(threads "${no_stack}" "    if (stack_addr == 0) {
        r1_ppu_cancel(tickets[slot]);
        table_unlock();")
        set(park "        t->state = PPU_THREAD_STATE_RUNNING; /* leave it parked */")
        r1_hook(threads "${park}" "        r1_ppu_cancel(tickets[slot]);\n${park}")
        set(failed "    if (t->host_thread == NULL) {\n        stack_give(t);")
        r1_hook(threads "${failed}" "    if (t->host_thread == NULL) {
        r1_ppu_cancel(tickets[slot]);
        stack_give(t);")
        set(info "    ppu_thread_info* info = (ppu_thread_info*)param;")
        r1_hook(threads "${info}" "${info}
    const int admitted = r1_ppu_bind(tickets[info - g_ppu_threads]);")
        r1_hook(threads "    if (g_ppu_thread_entry_trampoline) {"
            "    if (!admitted) {
        /* Late starter: skip guest dispatch but run normal CE slot cleanup. */
    } else if (g_ppu_thread_entry_trampoline) {")
        set(wait "    DWORD waited = WaitForSingleObject(t->finish_event, INFINITE);
    if (waited == WAIT_OBJECT_0)
        waited = t->host_thread ? WaitForSingleObject(t->host_thread, R1_PPU_EPILOGUE_MS) : WAIT_FAILED;
    if (waited != WAIT_OBJECT_0) {")
        r1_hook(threads "${wait}"
            "    HANDLE events[] = {r1_ppu_stop_event(), t->finish_event};
    DWORD waited = WaitForMultipleObjects(2, events, FALSE, INFINITE);
    if (waited == WAIT_OBJECT_0 + 1) {
        events[1] = t->host_thread;
        waited = WaitForMultipleObjects(2, events, FALSE, R1_PPU_EPILOGUE_MS);
    }
    if (waited != WAIT_OBJECT_0 + 1) {")
    endif()
    file(CONFIGURE OUTPUT "${out}/sys_ppu_thread.c" CONTENT "@threads@" @ONLY)
    set_property(SOURCE ${units} TARGET_DIRECTORY ps3recomp_runtime PROPERTY INCLUDE_DIRECTORIES
        "${sdk}/include" "${ce}" "${R1_CE_ROOT}/include")
    set_property(SOURCE ${units} TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
        COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    set(${output} ${units} PARENT_SCOPE)
endfunction()
