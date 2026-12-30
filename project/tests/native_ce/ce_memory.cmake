# Keep the CE syscall bodies and accounting; take placement policy from R1.
function(r1_memory_slice var first last output)
    string(FIND "${${var}}" "${first}" start)
    if(start LESS 0)
        message(FATAL_ERROR "Missing memory hook: ${first}")
    endif()
    string(SUBSTRING "${${var}}" ${start} -1 tail)
    string(FIND "${tail}" "${last}" length)
    if(length LESS 1)
        message(FATAL_ERROR "Missing memory hook after ${first}: ${last}")
    endif()
    string(SUBSTRING "${tail}" 0 ${length} section)
    set(${output} "${section}" PARENT_SCOPE)
endfunction()

function(r1_ce_memory output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(unit "${CMAKE_CURRENT_BINARY_DIR}/ce_memory/sys_memory.c")
    foreach(root IN ITEMS sdk R1_CE_ROOT)
        set(path "${${root}}/runtime/syscalls/sys_memory.c")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
        file(READ "${path}" ${root}_memory)
    endforeach()
    set(ce "${R1_CE_ROOT_memory}")
    # The CE video target supplies the watch registry; use R1's syscall ABI.
    r1_memory_slice(ce "#include \"../../include/ps3emu/vm_watch.h\"" "/* ---" watch)
    r1_hook(ce "${watch}" "#include \"${R1_CE_ROOT}/include/ps3emu/vm_watch.h\"\n")
    r1_memory_slice(sdk_memory "#define SYS_MEM_ALLOC_BASE" "static uint32_t s_mapper_bump_ptr" bounds)
    r1_memory_slice(ce "/* Guest window handed" "static uint32_t s_mapper_bump_ptr" windows)
    r1_hook(ce "${windows}" "${bounds}
int sys_memory_in_user_windows(uint32_t addr)
{
    return addr >= SYS_MEM_ALLOC_BASE && addr < SYS_MEM_ALLOC_END;
}
")
    r1_memory_slice(sdk_memory "/* Find an aligned gap" "int64_t sys_memory_allocate(" first_fit)
    r1_memory_slice(ce "/* Freed ranges," "/* Guest threads" freelist)
    r1_hook(ce "${freelist}" "${first_fit}")
    r1_memory_slice(ce "/* sys_memory_allocate and" "static int64_t memory_allocate" comment)
    r1_hook(ce "${comment}" "")
    r1_hook(ce " || !g_sys_mem_containers[cid - 1].active" "")
    r1_hook(ce "if (ct && size > ct->total_size - ct->used_size)" [=[if (ct && !ct->active) {
        bump_unlock(); return (int64_t)(int32_t)CELL_ESRCH;
    }
    if (size > (ct ? ct->total_size - ct->used_size : SYS_MEM_USER_TOTAL - s_total_allocated))]=])
    r1_memory_slice(ce "    /* A freed range first:" "    /* Find a free allocation slot" bump)
    r1_hook(ce "${bump}" "")
    r1_memory_slice(ce "    /* SYS_MEM_TRACE=" "    if (ct) ct->used_size +=" placement)
    r1_hook(ce "${placement}" [=[    uint32_t alloc_addr = user_address(size, alignment);
    if (!alloc_addr || vm_commit(alloc_addr, size) != CELL_OK) {
        bump_unlock(); return (int64_t)(int32_t)CELL_ENOMEM;
    }
    memset(vm_to_host(alloc_addr), 0, size);
    if (alloc_addr + size > g_sys_mem_bump_ptr) g_sys_mem_bump_ptr = alloc_addr + size;
]=])
    r1_memory_slice(ce "    /* Commit the pages (window" "    if (addr_out != 0)" commit)
    r1_hook(ce "${commit}" "")
    r1_memory_slice(ce "            vm_watch_unarm(addr, size);" "            return CELL_OK;" release)
    r1_hook(ce "${release}" "            vm_watch_unarm(addr, size);\n            bump_unlock();\n")
    r1_hook(ce "    s_free_n = 0;\n    s_free_bytes = 0;\n" "")

    # One reservation ledger for 330 and direct 341 blocks. Re-scan gaps
    # after free, never hand direct blocks to the search-and-map bridge.
    r1_hook(ce "        { SYS_MEM_OVERFLOW_BASE, sys_mem_overflow_end() },\n" "")
    # PS3_MAPPER_BASE (CE 4e9e228a) moves where the gap search starts.
    r1_hook(ce "static uint32_t s_mapper_bump_ptr = SYS_MAPPER_BASE;"
        "static uint32_t s_r1_mapper_base = SYS_MAPPER_BASE;   /* PS3_MAPPER_BASE */")
    r1_hook(ce "    s_mapper_bump_ptr = SYS_MAPPER_BASE;\n" "    s_r1_mapper_base = SYS_MAPPER_BASE;\n")
    r1_hook(ce "s_mapper_bump_ptr = (uint32_t)v;" "s_r1_mapper_base = (uint32_t)v;")
    r1_hook(ce "mapper_address(uint64_t requested, uint64_t alignment)"
        "mapper_address(uint64_t requested, uint64_t alignment, int direct)")
    r1_hook(ce "    uint64_t addr = ((uint64_t)s_mapper_bump_ptr" [=[    int slot = 0;
    while (slot < SYS_MEMORY_ALLOC_MAX && s_mapper_reservations[slot].start) ++slot;
    if (slot == SYS_MEMORY_ALLOC_MAX) return 0;
    if (alignment < VM_PAGE_SIZE) alignment = VM_PAGE_SIZE;
    uint64_t addr = ((uint64_t)s_r1_mapper_base]=])
    r1_hook(ce "        uint64_t next = s_image_query ? s_image_query(addr," [=[        if (addr + size > SYS_MAPPER_END) return 0;
        uint64_t next = s_image_query ? s_image_query(addr,]=])
    r1_hook(ce "        if (next == addr) break;" [=[        for (int i = 0; i < SYS_MEMORY_ALLOC_MAX; ++i) {
            const mapper_reservation* r = &s_mapper_reservations[i];
            if (addr < r->end && r->start < addr + size && r->end > next) next = r->end;
        }
        if (next == addr) break;
        if (next < addr || next >= SYS_MAPPER_END) return 0;]=])
    r1_hook(ce "    s_mapper_bump_ptr = (uint32_t)(addr + size);" [=[    mapper_reservation* r = &s_mapper_reservations[slot];
    r->start = (uint32_t)addr;
    r->end = (uint32_t)(addr + size);
    r->next = direct ? 0 : r->start;
    if (direct) memset(vm_to_host(r->start), 0, (size_t)size);]=])
    r1_memory_slice(ce "    int slot = -1;\n    for (int i = 0; i < SYS_MEMORY_ALLOC_MAX; ++i)" "    bump_unlock();" reserve)
    r1_hook(ce "${reserve}" "    uint32_t addr = mapper_address(size, alignment, 0);\n")
    r1_hook(ce "mapper_address(size, VM_PAGE_SIZE)" "mapper_address(size, VM_PAGE_SIZE, 1)")
    r1_hook(ce "if (r->start && ((!start" "if (r->next && ((!start")
    r1_hook(ce "    found->next = (uint32_t)end;" "    memset(vm_to_host((uint32_t)addr), 0, size);\n    found->next = (uint32_t)end;")
    r1_memory_slice(ce "    /* uint32_t addr = LV2_ARG_U32(ctx, 0); */" "\n}" stub)
    r1_hook(ce "${stub}" [=[    uint32_t addr = LV2_ARG_U32(ctx, 0);
    bump_lock();
    for (int i = 0; i < SYS_MEMORY_ALLOC_MAX; ++i) {
        mapper_reservation* r = &s_mapper_reservations[i];
        if (addr && r->start == addr) {
            for (int j = 0; j < SYS_MMAPPER_SHARED_MAX; ++j) {
                sys_mmapper_shared_info* s = &g_sys_mmapper_shared[j];
                if (s->addr >= addr && s->addr < r->end) s->addr = 0;
            }
            vm_watch_unarm(addr, r->end - addr);
            memset(r, 0, sizeof(*r));
            bump_unlock(); return CELL_OK;
        }
    }
    bump_unlock(); return (int64_t)(int32_t)CELL_EINVAL;]=])

    # A fixed shared mapping may only consume unused space inside a live
    # reservation, not commit over the title image or a direct mapping.
    r1_hook(ce "    int slot = -1;\n    for (int i = 0; i < SYS_MMAPPER_SHARED_MAX;" [=[    if (!size || size > UINT32_MAX - (VM_PAGE_SIZE - 1u))
        return (int64_t)(int32_t)CELL_EINVAL;
    bump_lock();
    int slot = -1;
    for (int i = 0; i < SYS_MMAPPER_SHARED_MAX;]=])
    r1_hook(ce "    if (slot < 0)\n        return (int64_t)(int32_t)CELL_EAGAIN;"
        "    if (slot < 0) { bump_unlock(); return (int64_t)(int32_t)CELL_EAGAIN; }")
    r1_hook(ce "    s->addr   = 0;" "    s->addr   = 0;\n    bump_unlock();")
    r1_memory_slice(ce "    if (!s->active)" "\n}" mapping)
    r1_hook(ce "${mapping}" [=[    bump_lock();
    if (!s->active) { bump_unlock(); return (int64_t)(int32_t)CELL_ESRCH; }
    for (int i = 0; i < SYS_MEMORY_ALLOC_MAX; ++i) {
        mapper_reservation* r = &s_mapper_reservations[i];
        if (!r->next || addr < r->next || (addr & (VM_PAGE_SIZE - 1u)) ||
            (uint64_t)addr + s->size > r->end) continue;
        int32_t rc = vm_commit(addr, s->size);
        if (rc == CELL_OK) {
            memset(vm_to_host(addr), 0, s->size);
            s->addr = addr;
            r->next = addr + s->size;
        }
        bump_unlock(); return rc;
    }
    bump_unlock(); return (int64_t)(int32_t)CELL_EINVAL;]=])
    file(CONFIGURE OUTPUT "${unit}" CONTENT "@ce@" @ONLY)
    set_source_files_properties("${unit}" TARGET_DIRECTORY ps3recomp_runtime PROPERTIES
        INCLUDE_DIRECTORIES "${sdk}/runtime/syscalls;${sdk}/include"
        COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS")
    set(${output} "${unit}" PARENT_SCOPE)
endfunction()
