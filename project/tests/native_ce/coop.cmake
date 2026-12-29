if(NOT R1_CE_IMMEDIATE OR NOT R1_CE_D24_ROUND OR R1_CE_RESPONSE OR R1_CE_CONTROL_IMAGES OR R1_CE_PASS_TRACE)
    message(FATAL_ERROR "Co-op probes require the private parity configuration")
endif()

# Only host input is substituted. Do not change guest arguments, branches or save data.
set(pad "${sdk}/libs/input/cellPad.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pad}")
file(READ "${pad}" body)
set(anchor "for (int _i = 0; _i < PAD_MAX_HOST_PORTS; _i++) s_data_fresh[_i] = 1;")
r1_hook(body "${anchor}" [=[
    for (int i = 0; i < 2; ++i) {
        PadHostState* state = &s_host_state[i];
        state->connected = 1;
        state->analog_lx = state->analog_ly = state->analog_rx = state->analog_ry = 128;
        state->buttons = 0;
        s_data_fresh[i] = 1;
    }
    return;]=])
set(last "vm_write16((unsigned long long)ea + 4 + (unsigned int)_i * 2, data->button[_i]);")
r1_hook(body "${last}" "${last}
        if (port_no < 2 && data->len) {
            static int previous[2] = {-1, -1};
            int buttons = data->button[2] | (data->button[3] << 8);
            if (previous[port_no] != buttons) {
                previous[port_no] = buttons;
                fprintf(stderr, \"[coop-pad] %u %d\\n\", port_no, buttons);
            }
        }")
get_target_property(units ps3recomp_runtime SOURCES)
if(NOT pad IN_LIST units)
    message(FATAL_ERROR "Missing pad backend")
endif()
file(CONFIGURE OUTPUT "${generated}/coop_pad.c" CONTENT "@body@" @ONLY)
list(REMOVE_ITEM units "${pad}")
list(APPEND units "${generated}/coop_pad.c")
set_property(TARGET ps3recomp_runtime PROPERTY SOURCES "${units}")

if(R1_CE_FRONTEND)
    set(probes 005 006)
else()
    set(probes 004)
endif()
foreach(index IN LISTS probes)
    set(unit "ppu_recomp_${index}.cpp")
    set(input_path "${port}/${lift_dir}/${unit}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input_path}")
    file(READ "${input_path}" body)
    set(replaced_objects ${objects})
    list(FILTER replaced_objects INCLUDE REGEX "/${lift_dir}/ppu_recomp_${index}\\.cpp\\.obj$")
    list(LENGTH replaced_objects count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "Expected one object for ${unit}")
    endif()
    list(REMOVE_ITEM objects ${replaced_objects})
    if(index STREQUAL "005")
        set(entries 002952CC 00295338 00295238)
    elseif(index STREQUAL "006")
        set(entries 003347BC 003345D8)
    else()
        set(entries 002696D8 00269470)
        set(anchor "ctx->lr = R_lr = 0x00269990; func_000108C0(ctx);")
        r1_hook(body "${anchor}" "fprintf(stderr, \"[coop-route] consume %u %u %u\\n\", (unsigned)R_3, (unsigned)R_4, (unsigned)R_6);
        ${anchor}")
        set(anchor "ctx->lr = R_lr = 0x0026820C; func_002B2FC0(ctx);")
        r1_hook(body "${anchor}" "fprintf(stderr, \"[coop-route] reset\\n\"); ${anchor}")
    endif()
    foreach(addr IN LISTS entries)
        set(anchor "void func_${addr}(ppu_context* ctx) {")
        r1_hook(body "${anchor}" "${anchor}
        fprintf(stderr, \"[coop-route] ${addr} %u %u\\n\", (unsigned)ctx->gpr[3], (unsigned)ctx->gpr[4]);")
    endforeach()
    set(output "${generated}/coop_${unit}")
    file(CONFIGURE OUTPUT "${output}" CONTENT "#include <stdio.h>\n@body@" @ONLY)
    set_source_files_properties("${output}" PROPERTIES COMPILE_DEFINITIONS PPU_FIXED_BOUNDS
        COMPILE_OPTIONS "/w;/bigobj;/clang:-O2;/clang:-march=x86-64-v3;/clang:-ffp-contract=off;/clang:-fno-math-errno;/Zc:tlsGuards-")
    list(APPEND host_sources "${output}")
endforeach()
