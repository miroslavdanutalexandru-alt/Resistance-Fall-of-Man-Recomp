# Replace a title-dependent interval, leaving the shared code on either side
# in CE. Both sources must still contain the same ordered boundaries.
function(r1_loader_section unit first last)
    foreach(src IN ITEMS ${unit} sdk_${unit})
        string(FIND "${${src}}" "${first}" begin)
        if(last STREQUAL "")
            string(LENGTH "${${src}}" end)
        else()
            string(FIND "${${src}}" "${last}" end)
        endif()
        if(begin LESS 0 OR end LESS_EQUAL begin)
            message(FATAL_ERROR "Missing ${src} section: ${first} ... ${last}")
        endif()
        math(EXPR size "${end} - ${begin}")
        string(SUBSTRING "${${src}}" ${begin} ${size} ${src}_section)
    endforeach()
    r1_hook(${unit} "${${unit}_section}" "${sdk_${unit}_section}")
    set(${unit} "${${unit}}" PARENT_SCOPE)
endfunction()

function(r1_ce_loader out)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/ce_host/runtime/ppu")
    set(generated "")
    set(ce "${R1_CE_ROOT}")
    foreach(unit IN ITEMS loader hle)
        foreach(root IN ITEMS sdk ce)
            set(path "${${root}}/runtime/ppu/ppu_${unit}.cpp")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
            file(READ "${path}" ${root}_${unit})
        endforeach()
        set(${unit} "${ce_${unit}}")
    endforeach()

    # R1's lifted VM and SPU reservations do not use CE's page bitmap.
    r1_loader_section(loader "#include <vector>" "#include <sys/mman.h>")
    r1_loader_section(loader " * to failures only with PS3_SCTRACE=fail."
        "    /* Resolve the GUEST function")
    r1_loader_section(loader "uint32_t spu_registry_size(void);" "static SampHG*  s_samp_map")
    r1_loader_section(loader "                s_t2_id[k], (unsigned long long)s_t2_guest[k],"
        "    /* Self-check: does .pdata")
    r1_loader_section(loader " * which is how an SPURS idle service"
        "    if (ok && g_ww_lo && (uint32_t)ea + 4u >= g_ww_lo")
    r1_loader_section(loader "     * silently disarming the guard."
        "/* ---- malloc allocation tracker")

    # The title registry, indirect calls and profile lookup share one ABI.
    r1_loader_section(loader "/* Cross-fragment trampoline pointer" "/* Correct native memmove override")
    r1_loader_section(loader "static void ps3_indirect_call_impl(ppu_context* ctx);"
        "      if(ctr_n>0){ ctr_n--;")
    r1_loader_section(loader "    /* SPURS trace: log calls into libsre" "    /* Garbage virtual-call guard")

    # Retain the title's syscall timing, crash state and LV2 dispatch.
    r1_loader_section(loader " * numbers fall through to the return-CELL_OK stub."
        "    /* PS3_SCTRACE_TID:")
    r1_loader_section(loader "         * this title's state were wrong because of it."
        " * Minimal big-endian ELF64 loader:")

    # CE loads the ELF. R1's VM has no separate CE callback stack region.
    r1_loader_section(loader " * The PRX path (sys_initialize_tls"
        "    if (g_tls_filesz) memcpy(vm_base + base")
    r1_loader_section(loader "void ppu_register_opd_fixup(" "    /* For samplers on other threads")
    r1_loader_section(loader "            while (*s && argc_n < 31)"
        "        /* Read back: demand-committed pages")
    r1_loader_section(loader "    /* Also print the RAW module RVAs." "")

    # Keep the CE registry and fast dispatch, wrapping calls in R1's timer.
    set(entry "extern \"C\" void ps3_hle_call(uint32_t nid, ppu_context* ctx)\n{")
    r1_section(timing sdk_hle "/* RFOM_GPU_TIMING=1:" "    /* HLE_BT_EVERY=")
    r1_hook(hle "${entry}" "${timing}")
    string(PREPEND hle "#define PPU_NO_INLINE_STORES\n")

    foreach(unit IN ITEMS loader hle)
        if(unit STREQUAL "loader")
            r1_hook(loader "include \"../" "include \"${sdk}/runtime/")
        else()
            r1_hook(hle "include \"../" "include \"${ce}/runtime/")
        endif()
        set(path "${dir}/ppu_${unit}.cpp")
        set_property(SOURCE "${path}" PROPERTY INCLUDE_DIRECTORIES "${ce}/runtime/ppu" "${ce}/include")
        file(CONFIGURE OUTPUT "${path}" CONTENT "@${unit}@" @ONLY)
        list(APPEND generated "${path}")
    endforeach()
    set(${out} ${generated} PARENT_SCOPE)
endfunction()
