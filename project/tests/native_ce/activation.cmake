# Opt in only with CMAKE_PROJECT_R1NativeCE_INCLUDE in a fresh level build.
function(activation_hook anchor addition)
    string(FIND "${body}" "${anchor}" first)
    string(FIND "${body}" "${anchor}" last REVERSE)
    if(first LESS 0 OR NOT first EQUAL last)
        message(FATAL_ERROR "Missing or ambiguous activation anchor: ${anchor}")
    endif()
    string(REPLACE "${anchor}" "${addition}" updated "${body}")
    set(body "${updated}" PARENT_SCOPE)
endfunction()

function(activation_units)
    if(NOT R1_CE_COOP OR R1_CE_FRONTEND OR NOT TARGET r1_native_ce_game)
        message(FATAL_ERROR "Activation requires the private co-op child")
    endif()
    get_target_property(units r1_native_ce_game SOURCES)
    set(original "${generated}/coop_ppu_recomp_004.cpp")
    set(obj ${units})
    list(FILTER obj INCLUDE REGEX "/${lift_dir}/ppu_recomp_005\\.cpp\\.obj$")
    list(LENGTH obj count)
    if(NOT original IN_LIST units OR NOT count EQUAL 1)
        message(FATAL_ERROR "Unexpected co-op link inputs")
    endif()
    list(REMOVE_ITEM units "${original}" "${obj}")
    set(other "${port}/${lift_dir}/ppu_recomp_005.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${other}")
    foreach(index IN ITEMS 004 005)
        if(index STREQUAL "004")
            file(READ "${original}" body)
            set(a "ctx->lr = R_lr = 0x00268314; func_0014CF0C(ctx);")
            activation_hook("${a}" [=[
        fprintf(stderr, "[warp] store %p %u %u %u %u\n", (void*)ctx,
                vm_read32(R_8 + 0x4F8), vm_read32(0x1017F38C), (unsigned)R_9, vm_read32(R_9));
        ctx->lr = R_lr = 0x00268314; func_0014CF0C(ctx);]=])
            set(a "if ((!((R_cr >> 1) & 1))) goto loc_00237D54;")
            activation_hook("${a}" [=[
        {
            unsigned script = vm_read32(0x1033F87C);
            unsigned table = script && vm_read32(script + 20) == 465 ? vm_read32(script + 4) : 0;
            fprintf(stderr, "[warp] compare %p %u %u %u %u %u %u %u\n", (void*)ctx,
                    (unsigned)R_3, (unsigned)R_11, (unsigned)R_9, (unsigned)R_0,
                    table ? vm_read32(table + 231*4) : 0, table ? vm_read32(table + 232*4) : 0,
                    table ? vm_read32(table + 345*4) : 0);
        }
        if ((!((R_cr >> 1) & 1))) goto loc_00237D54;
        fprintf(stderr, "[warp] match %p %u %u\n", (void*)ctx, (unsigned)R_3, vm_read32(R_3 + 4));]=])
            set(a "void func_00242144(ppu_context* ctx) {")
            activation_hook("${a}" [=[void func_00242144(ppu_context* ctx) {
        const unsigned warp_cmd = (unsigned)ctx->gpr[3];
        fprintf(stderr, "[warp] position %p %u %u %u\n", (void*)ctx, warp_cmd,
                vm_read32(warp_cmd + 0x44), vm_read32(warp_cmd + 0x48));]=])
            set(a "ctx->lr = R_lr = 0x00242738; func_002AA2C4(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;")
            activation_hook("${a}" [=[{
            const unsigned player = (unsigned)R_3, matrix = (unsigned)R_4;
            fprintf(stderr, "[warp] apply %p %u %u %u %u %u %u %u %u\n", (void*)ctx, warp_cmd,
                    vm_read32(R_1 + 0x70), vm_read32(0x1030FBA0), player, matrix,
                    vm_read32(matrix + 48), vm_read32(matrix + 52), vm_read32(matrix + 56));
            ctx->lr = R_lr = 0x00242738; func_002AA2C4(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;
            fprintf(stderr, "[warp] returned %p %u %u %u %u %u\n", (void*)ctx, warp_cmd, player,
                    vm_read32(player + 0x3E80), vm_read32(player + 0x3E84), vm_read32(player + 0x3E88));
        }]=])
            foreach(ret IN ITEMS 002425C8 00242628)
                set(a "ctx->lr = R_lr = 0x${ret}; func_00226450(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;")
                activation_hook("${a}" "${a}
        fprintf(stderr, \"[warp] select %p %u %u %u %u\\n\", (void*)ctx, warp_cmd,
                (unsigned)R_19, (unsigned)R_3, vm_read32(R_1 + 0x70));")
            endforeach()
        else()
            file(READ "${other}" body)
            set(a "void func_002AA2C4(ppu_context* ctx) {")
            activation_hook("${a}" "${a}
        const bool warp_from_script = ctx->lr == 0x00242738;
        const unsigned warp_matrix = (unsigned)ctx->gpr[4];")
            set(a "ctx->lr = R_lr = 0x002AA3C0; func_002A984C(ctx);")
            activation_hook("${a}" [=[if (warp_from_script)
            fprintf(stderr, "[warp] preground %p %u %u %u %u %u\n", (void*)ctx, (unsigned)R_31, warp_matrix,
                    vm_read32(R_31 + 0x3E80), vm_read32(R_31 + 0x3E84), vm_read32(R_31 + 0x3E88));
        ctx->lr = R_lr = 0x002AA3C0; func_002A984C(ctx);]=])
            set(a "loc_002AA3E0:")
            activation_hook("${a}" "${a}
        if (warp_from_script)
            fprintf(stderr, \"[warp] adjusted %p %u %u %u %u %u\\n\", (void*)ctx, (unsigned)R_31, warp_matrix,
                    vm_read32(R_31 + 0x3E80), vm_read32(R_31 + 0x3E84), vm_read32(R_31 + 0x3E88));")
        endif()
        set(output "${generated}/activation_${index}.cpp")
        file(CONFIGURE OUTPUT "${output}" CONTENT "#include <stdio.h>\n@body@" @ONLY)
        foreach(prop IN ITEMS COMPILE_DEFINITIONS COMPILE_OPTIONS)
            get_source_file_property(flags "${original}" ${prop})
            set_source_files_properties("${output}" PROPERTIES ${prop} "${flags}")
        endforeach()
        list(APPEND units "${output}")
    endforeach()
    set_property(TARGET r1_native_ce_game PROPERTY SOURCES "${units}")
endfunction()

cmake_language(DEFER CALL activation_units)
