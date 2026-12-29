# Queue after the CP1 composition; never modify its source or build directory.
if(NOT R1_CE_FRONTEND)
    include("${CMAKE_CURRENT_LIST_DIR}/activation.cmake")
endif()

function(progress_insert anchor extra)
    string(FIND "${body}" "${anchor}" first)
    string(FIND "${body}" "${anchor}" last REVERSE)
    if(first LESS 0 OR NOT first EQUAL last)
        message(FATAL_ERROR "Missing/ambiguous progress anchor: ${anchor}")
    endif()
    string(REPLACE "${anchor}" "${anchor}\n${extra}" result "${body}")
    set(body "${result}" PARENT_SCOPE)
endfunction()

function(progress_units)
    if(NOT R1_CE_COOP OR NOT TARGET r1_native_ce_game)
        message(FATAL_ERROR "Progress requires isolated co-op")
    endif()
    set(save "${sdk}/libs/system/cellSaveData.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${save}")
    get_target_property(runtime ps3recomp_runtime SOURCES)
    if(NOT save IN_LIST runtime)
        message(FATAL_ERROR "Unexpected save backend")
    endif()
    file(READ "${save}" body)
    progress_insert("/* Core save/load implementation shared by List/Fixed/Auto variants */"
        "\nextern void progress_hash(const void*, char[65]);")
    progress_insert("if (!dirName || !funcStat)\n        return CELL_SAVEDATA_ERROR_PARAM;" [=[
    char profile_hash[65] = {0};
    unsigned profile_ops = 0;]=])
    progress_insert("s32 exc = process_file_op(save_path, &fileSet);" [=[
            if (exc == 13192 && fileSet.fileOffset == 0 && fileSet.fileSize == 13192 &&
                fileSet.fileBufSize == 13192 && fileSet.fileType == 0 && fileSet.fileName &&
                fileSet.fileOperation == (unsigned)is_save && !strcmp(fileSet.fileName, "PROFILE.SAV")) {
                ++profile_ops;
                progress_hash(fileSet.fileBuf, profile_hash);
            }]=])
    progress_insert("is_save ? \"SAVE\" : \"LOAD\", dirName);" [=[
    if (!strcmp(dirName, "BCUS98107_PROFILE")) {
        const char* hash = profile_ops == 1 && profile_hash[0] ? profile_hash : "invalid";
        printf("[cp-io] %s %s\n", is_save ? "SAVE" : "LOAD", hash);
        fprintf(stderr, "[cp-io] %s %s\n", is_save ? "SAVE" : "LOAD", hash);
    }]=])
    file(CONFIGURE OUTPUT "${generated}/progress_save.c" CONTENT "@body@" @ONLY)
    list(REMOVE_ITEM runtime "${save}")
    list(APPEND runtime "${generated}/progress_save.c" "${CMAKE_CURRENT_SOURCE_DIR}/progress_io.c")
    target_include_directories(ps3recomp_runtime PRIVATE "${sdk}/libs/system")
    target_link_libraries(r1_native_ce_game PRIVATE bcrypt)
    if(NOT R1_CE_FRONTEND)
        set(pad "${generated}/coop_pad.c")
        if(NOT pad IN_LIST runtime)
            message(FATAL_ERROR "Not the virtual co-op input source")
        endif()
        file(READ "${pad}" body)
        progress_insert("if (port_no < 2 && data->len) {" [=[
            if (data->len >= 8)
                fprintf(stderr, "[cp-pad] %llu %u %u %u\n", GetTickCount64(), port_no,
                        (unsigned)data->button[6], (unsigned)data->button[7]);]=])
        file(CONFIGURE OUTPUT "${generated}/progress_pad.c" CONTENT "@body@" @ONLY)
        list(REMOVE_ITEM runtime "${pad}")
        list(APPEND runtime "${generated}/progress_pad.c")
    endif()
    set_property(TARGET ps3recomp_runtime PROPERTY SOURCES "${runtime}")
    if(R1_CE_FRONTEND)
        return()
    endif()

    get_target_property(units r1_native_ce_game SOURCES)
    foreach(index IN ITEMS 004 005)
        set(original "${generated}/activation_${index}.cpp")
        if(NOT original IN_LIST units)
            message(FATAL_ERROR "Missing activation unit")
        endif()
        file(READ "${original}" body)
        if(index STREQUAL "004")
            progress_insert("void func_0023E704(ppu_context* ctx) {" [=[
        unsigned progress_player = 0;]=])
            progress_insert("0x0023E778; func_0014CF3C(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;" [=[
        progress_player = (unsigned)R_3;]=])
            progress_insert("loc_0023E858:" [=[
        if (vm_read32(R_26 + 0x40) == 0 && vm_read32(R_26 + 0x44) == 51) {
            progress_owner(ctx, progress_player, "hit");
            fprintf(stderr, "[progress] hit %p %u %u %u 0 51\n", (void*)ctx, progress_player,
                    (unsigned)R_26, vm_read32(R_26 + 4));
        }]=])
            progress_insert("goto loc_00237C6C;" [=[
        if (R_9 == 2)
            fprintf(stderr, "[progress] less %p %u %u %u %u\n", (void*)ctx, (unsigned)R_3,
                    vm_read32(R_3 + 4), (unsigned)R_0, (unsigned)R_9);]=])
            progress_insert("goto loc_00237AC0;\n        ctx->gpr[3] = R_3 = vm_read32(R_31 + 0x3C);" [=[
        fprintf(stderr, "[progress] advance %p %u %u\n", (void*)ctx, (unsigned)R_31, (unsigned)R_3);]=])
            progress_insert("loc_00268AC8:\n        vm_write32(R_9 + 0x0, R_3);" [=[
        fprintf(stderr, "[progress] store %p %u %u %u\n", (void*)ctx, (unsigned)R_9,
                (unsigned)R_0, vm_read32(R_9));]=])
            progress_insert("0x0023819C; func_001E2AC0(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;" [=[
        {
            unsigned script = vm_read32(0x1033F87C);
            unsigned table = script && vm_read32(script + 20) == 465 ? vm_read32(script + 4) : 0;
            if (table && vm_read32(table + 346*4) == (unsigned)R_29)
                fprintf(stderr, "[progress] bridge %p %u %u\n", (void*)ctx, (unsigned)R_29, vm_read32(R_29 + 4));
        }]=])
            progress_insert("0x00242738; func_002AA2C4(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;" [=[
            progress_owner(ctx, player, "spawn");]=])
            progress_insert("#include \"ppu_recomp.h\"" [=[
extern "C" unsigned long long progress_ms(void);
static void progress_owner(ppu_context* ctx, unsigned player, const char* phase) {
    unsigned ctrl = player ? vm_read32(player + 0x3E90) : 0;
    fprintf(stderr, "[cp-owner] %s %p %llu %u %u %u\n", phase, (void*)ctx, progress_ms(),
            player, ctrl, ctrl ? vm_read32(ctrl + 0x1AB8) : ~0u);
}]=])
        else()
            progress_insert("void func_002B2BE0(ppu_context* ctx) {" [=[
        const bool progress_copy = ctx->lr == 0x00268C44;
        const unsigned progress_arm = (unsigned)ctx->gpr[4];
        unsigned progress_dest = 0;]=])
            progress_insert("0x002B2C3C; func_002B24A0(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;" [=[
        progress_dest = (unsigned)R_3;]=])
            progress_insert("loc_002B2C7C:" [=[
        if (progress_copy && progress_dest)
            fprintf(stderr, "[progress] record %p %u %u %u\n", (void*)ctx, progress_arm,
                    vm_read32(progress_dest + 0x4F8), vm_read32(progress_dest + 0x4FC));]=])
        endif()
        set(output "${generated}/progress_${index}.cpp")
        file(CONFIGURE OUTPUT "${output}" CONTENT "@body@" @ONLY)
        foreach(prop IN ITEMS COMPILE_DEFINITIONS COMPILE_OPTIONS)
            get_source_file_property(flags "${original}" ${prop})
            set_source_files_properties("${output}" PROPERTIES ${prop} "${flags}")
        endforeach()
        list(REMOVE_ITEM units "${original}")
        list(APPEND units "${output}")
    endforeach()
    set_property(TARGET r1_native_ce_game PROPERTY SOURCES "${units}")
endfunction()

cmake_language(DEFER CALL progress_units)
