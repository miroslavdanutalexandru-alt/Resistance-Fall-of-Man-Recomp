# Called after the title SDK has created its runtime, in the isolated CE build only.
function(r1_ce_filesystem)
    get_target_property(origin ps3recomp_runtime SOURCE_DIR)
    if(NOT origin STREQUAL sdk OR NOT IS_ABSOLUTE "${R1_CE_ROOT}" OR
       R1_CE_ROOT STREQUAL sdk OR R1_CE_PROGRESS)
        message(FATAL_ERROR "Expected an isolated CE runtime without the SDK progress_save hook")
    endif()

    get_target_property(units ps3recomp_runtime SOURCES)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/r1_ce_filesystem")
    foreach(path IN ITEMS filesystem/cellFs system/cellSaveData system/cellSysutil)
        get_filename_component(name "${path}" NAME)
        set(old "${sdk}/libs/${path}.c")
        set(src "${R1_CE_ROOT}/libs/${path}.c")
        set(matches "${units}")
        list(FILTER matches INCLUDE REGEX "(^|/)${name}\\.c$")
        if(NOT matches STREQUAL old OR NOT EXISTS "${src}" OR
           NOT EXISTS "${R1_CE_ROOT}/libs/${path}.h")
            message(FATAL_ERROR "Missing or ambiguous R1 CE replacement for ${path}")
        endif()
        list(FIND units "${old}" index)
        list(REMOVE_AT units ${index})
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
        file(READ "${src}" body)
        if(name STREQUAL "cellFs")
            # Only read-only operations may resolve to mod files.
            r1_fs_replace("static int translate_path(const char* ps3_path, char* host_buf, size_t buf_size)"
                "extern int ps3_vfs_open_is_read_only(uint32_t flags);
static int translate_mode(const char* ps3_path, char* host_buf, size_t buf_size, int reading)")
            r1_fs_replace("extern void ps3_vfs_ps3game_fallback(char* path, size_t cap);"
                "extern void ps3_vfs_ps3game_fallback_ex(char* path, size_t cap, int reading);")
            r1_fs_replace("ps3_vfs_ps3game_fallback(translated, sizeof(translated));"
                "ps3_vfs_ps3game_fallback_ex(translated, sizeof(translated), reading);")
            r1_fs_replace("return translate_path(ps3_path, host_buf, buf_size);"
                "return translate_mode(ps3_path, host_buf, buf_size, 1);
}
static int translate_path(const char* path, char* buf, size_t size)
{
    return translate_mode(path, buf, size, 0);")
            r1_fs_replace("if (translate_path(gpath(path), host_path, sizeof(host_path)) != 0) {"
                "if (translate_mode(gpath(path), host_path, sizeof(host_path), ps3_vfs_open_is_read_only((uint32_t)flags)) != 0) {")
            foreach(op IN ITEMS Stat Opendir)
                string(REGEX MATCH "s32 cellFs${op}\\([^}]+translate_path\\(gpath\\(path\\)" site "${body}")
                if(NOT site)
                    message(FATAL_ERROR "Missing read-only cellFs${op} hook")
                endif()
                string(REPLACE "translate_path(gpath(path)" "cellfs_translate_path(gpath(path)" read "${site}")
                r1_fs_replace("${site}" "${read}")
            endforeach()
        else()
            if(name STREQUAL "cellSaveData")
                # Keep the staged PS3_GAMEDATA_ROOT layout. Neither an inherited
                # save override nor a diagnostic dump may redirect writes.
                foreach(key IN ITEMS PS3_SAVEDATA_ROOT PS3_HDD0_ROOT PS3_SAVEDATA_DUMP)
                    r1_fs_replace("getenv(\"${key}\")" "NULL")
                endforeach()
                r1_fs_replace("#include \"cellSaveData.h\""
                    "#include \"cellSaveData.h\"\n#include \"${sdk}/libs/system/savedata_backup.h\"")
                r1_fs_replace("if (is_save && !is_new) save_backup(save_path, dirName);"
                    "if (is_save && !is_new) sdbk_before_save(save_path, dirName, s_save_root);")
            else()
                # R1 passes PROFILE.SAV from the frontend to the level via HDD1.
                # Mount must not erase it or clear a directory under the disc VFS.
                r1_fs_replace("    s_cache_mounted = 1;\n    syscache_clear_host(s_cache_path);"
                    "    s_cache_mounted = 1;")
                r1_fs_replace("if (s_cache_mounted) syscache_clear_host(s_cache_path);"
                    "const char* root = getenv(\"PS3_HDD1_ROOT\");\n    if (s_cache_mounted && root && *root) syscache_clear_host(s_cache_path);")
                if(NOT R1_CE_PHASE_A)
                    r1_fs_replace("{ extern void ps3_np_eula_tick(void); ps3_np_eula_tick(); }" "")
                endif()
                r1_fs_replace("getenv(\"PS3_LICENSE_AREA\")" "getenv(\"RFOM_LICENSE_AREA\")")
                if(NOT pin STREQUAL ce_admit_pin)
                    r1_fs_replace("#include \"cellSysutil.h\""
                        "#include \"cellSysutil.h\"\n#include \"${sdk}/include/ps3emu/port_pc_extras.h\"")
                    r1_fs_replace("v = CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CROSS;"
                        "v = pcx_enter_button(getenv(\"PS3_ENTER_BUTTON\")) ? CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CROSS : CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CIRCLE;")
                    r1_fs_replace("case CELL_SYSUTIL_SYSTEMPARAM_ID_PAD_RUMBLE:     v = 1;"
                        "case CELL_SYSUTIL_SYSTEMPARAM_ID_PAD_RUMBLE: v = pcx_parse_pct(getenv(\"PAD_RUMBLE\"), 100, 0, 100) > 0;")
                endif()
            endif()
        endif()
        if(name STREQUAL "cellSysutil" AND WIN32 AND R1_CE_SPU_STOP_FIXTURE)
            include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/callback_fixture/sysutil.cmake")
            r1_fence_sysutil(body)
        endif()
        set(src "${out}/${name}.c")
        file(CONFIGURE OUTPUT "${src}" CONTENT "@body@" @ONLY)
        # Source properties live in the SDK directory. Do not change the
        # header search order or reservation tracking of other SDK units.
        set_property(SOURCE "${src}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
            INCLUDE_DIRECTORIES "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/libs/system" "${R1_CE_ROOT}/libs/filesystem")
        set_property(SOURCE "${src}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
            COMPILE_DEFINITIONS SPU_COH_BITMAP_H spu_coh_line_reserved=spu_coh_is_reserved)
        list(INSERT units ${index} "${src}")
    endforeach()
    set_property(TARGET ps3recomp_runtime PROPERTY SOURCES "${units}")
endfunction()

function(r1_fs_replace anchor replacement)
    string(FIND "${body}" "${anchor}" first)
    string(FIND "${body}" "${anchor}" last REVERSE)
    if(first LESS 0 OR NOT first EQUAL last)
        message(FATAL_ERROR "Missing or ambiguous CE filesystem hook: ${anchor}")
    endif()
    string(REPLACE "${anchor}" "${replacement}" patched "${body}")
    set(body "${patched}" PARENT_SCOPE)
endfunction()
