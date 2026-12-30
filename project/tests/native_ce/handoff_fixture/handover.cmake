if(NOT R1_CE_HOST_RUNTIME OR R1_CE_YORK_AUTOSTART)
    message(FATAL_ERROR "Handover requires the CE host loader and manual menu boot")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../source_hook.cmake")
find_program(r1_objcopy llvm-objcopy REQUIRED)
find_program(r1_nm llvm-nm REQUIRED)
set(dual "${CMAKE_CURRENT_BINARY_DIR}/handover")
set(front_rule "${port}/build/build.ninja")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${front_rule}")
file(STRINGS "${front_rule}" front_row REGEX "^build ResistanceFoM\\.exe: ")
string(REPLACE "\\" "/" front_row "${front_row}")
if(NOT front_row MATCHES "^build ResistanceFoM\\.exe: [^ ]+ ([^|]+) \\|")
    message(FATAL_ERROR "Expected R1 frontend Ninja link rule")
endif()
separate_arguments(front_inputs UNIX_COMMAND "${CMAKE_MATCH_1}")
set(front_objects "")
set(front_outputs "")
foreach(input IN LISTS front_inputs)
    if(input MATCHES "^CMakeFiles/ResistanceFoM\\.dir/.+/recompiled/(ppu_recomp_([0-9]+|table)\\.cpp\\.obj)$")
        list(APPEND front_outputs "${dual}/${CMAKE_MATCH_1}")
        list(APPEND front_objects "${port}/build/${input}")
    endif()
endforeach()
if(NOT "${dual}/ppu_recomp_table.cpp.obj" IN_LIST front_outputs)
    message(FATAL_ERROR "Missing R1 frontend table")
endif()
add_custom_command(OUTPUT ${front_outputs}
    COMMAND "${CMAKE_COMMAND}" "-Dobjects=${front_objects}" "-Dout=${dual}"
        "-Dnm=${r1_nm}" "-Dobjcopy=${r1_objcopy}" -P "${CMAKE_CURRENT_LIST_DIR}/rename.cmake"
    DEPENDS ${front_objects} "${CMAKE_CURRENT_LIST_DIR}/rename.cmake" VERBATIM)
set_source_files_properties(${front_outputs} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
list(APPEND play_sources ${front_outputs})

# Only the interactive target sees the generated host variants.
foreach(unit IN ITEMS main stubs rfom_pcextra ppu_loader)
    if(unit STREQUAL "ppu_loader")
        set(original "${CMAKE_CURRENT_BINARY_DIR}/ce_host/runtime/ppu/ppu_loader.cpp")
    else()
        set(original "${port}/project/${unit}.cpp")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    endif()
    if(NOT original IN_LIST play_sources)
        message(FATAL_ERROR "Missing handover input: ${original}")
    endif()
    file(READ "${original}" src)
    set(header "#include \"${CMAKE_CURRENT_LIST_DIR}/handover.h\"")
    if(unit STREQUAL "main")
        set(anchor "int main(int argc, char** argv)")
        r1_hook(src "${anchor}" "${header}\n#include \"${CMAKE_CURRENT_LIST_DIR}/video_fixture.h\"\n${anchor}")
        r1_hook(src "    r1_install_input();" [=[
    if (argc == 2 && !strcmp(argv[1], "--video-fixture"))
        return r1_handover::video_fixture();
    if (argc == 2 && (!strcmp(argv[1], "--profile-level40") || !strcmp(argv[1], "--york"))) {
        if (!r1_handover::direct_level(!strcmp(argv[1], "--profile-level40"))) return 88;
#ifdef R1_CE_YORK_BENCH
        if (strcmp(argv[1], "--york")) return 88;
        strcpy_s(r1_handover::boot.args[0], "-nomovies");
        r1_handover::boot.argc = 1;
#endif
        return r1_handover::supervise();
    } else if (!getenv(r1_handover::channel)) {
        if (argc != 2 || strcmp(argv[1], "--menu")) return 88;
        return r1_handover::supervise();
    } else if (!r1_handover::receive() || argc != 2 ||
        strcmp(argv[1], r1_handover::menu() ? "game\\EBOOT.elf" : "game\\game.elf")) return 88;
    r1_install_input();]=])
        if(R1_CE_SPU)
            set_property(SOURCE "${dual}/main.cpp" APPEND PROPERTY COMPILE_DEFINITIONS R1_CE_SPU=1)
        endif()
    elseif(unit STREQUAL "rfom_pcextra")
        r1_hook(src "static struct PcExtraInit" "${header}\nstatic struct PcExtraInit")
        r1_hook(src "s_is_level_exe = true;" "s_is_level_exe = !r1_handover::menu();")
        r1_hook(src "extern \"C\" void r1_ce_play_tick(void)\n{\n    init_once();\n    movie_tick();"
            [=[extern "C" volatile int g_rfom_pause_ui;
#ifdef R1_CE_COLLECT_SPU_PROFILE
extern "C" int __llvm_profile_dump(void);
#endif
#ifdef R1_CE_ADMIT
extern "C" volatile LONG r1_handoff_count;
#endif
extern "C" void r1_ce_play_tick(void)
{
    init_once();
    movie_tick();
#ifdef R1_CE_YORK_BENCH
#ifdef R1_CE_ADMIT
    static LONG baseline;
    if (!s_bench_state) baseline = InterlockedCompareExchange(&r1_handoff_count, 0, 0);
#endif
    bench_tick(nullptr);
#ifdef R1_CE_ADMIT
    if (s_bench_state == 2) {
        const LONG total = InterlockedCompareExchange(&r1_handoff_count, 0, 0);
        fprintf(stderr, "[york] handoffs=%ld measured=%ld\n", total, total - baseline);
        fflush(stderr);
    }
#endif
    if (s_bench_state == 2) ExitProcess(0);
#endif
    static const bool profiling = getenv("R1_CE_LEVEL40_PROFILE") && getenv("RSX_START_BACKGROUND");
    if (profiling && !s_movie_on && s_is_level_exe) {
        static ULONGLONG retry;
        static bool announced;
        const auto now = GetTickCount64();
        const auto play = g_rfom_play_ms;
#ifdef R1_CE_COLLECT_SPU_PROFILE
        // ExitProcess and forced desktop teardown can both skip CRT exit handlers.
        static ULONGLONG active_since;
        static bool dumped;
        if (announced && !dumped && play && now - play < 250 && !g_rfom_pause_ui) {
            if (!active_since) active_since = now;
            if (now - active_since >= 15000) {
                dumped = true;
                fprintf(stderr, "[level40] profile dump rc=%d\n", __llvm_profile_dump());
                fflush(stderr);
            }
        }
#endif
        if (!announced && g_rfom_space_start && now >= retry) {
            g_pad_inj_sticks = 0x80808080u;
            g_pad_inj_clear = 0;
            g_pad_inj_btn = 8;
            g_pad_inj_until = now + 150;
            retry = now + 3000;
            fprintf(stderr, "[level40] Start on level card\n");
        }
        if (!announced && play && now - play < 250 && !g_rfom_space_start && !g_rfom_pause_ui) {
            fprintf(stderr, "[level40] player active\n");
            announced = true;
        }
    }]=])
    elseif(unit STREQUAL "stubs")
        string(FIND "${src}" "static void hle_game_process_exitspawn(" start)
        string(FIND "${src}" "/* The toolkit's live debug console" end)
        set(body "${header}\nstatic void hle_game_process_exitspawn(ppu_context* ctx)\n{\n    r1_handover::publish(ctx->gpr, vm_base);\n}\n\n")
    else()
        set(anchor "#include \"ppu_recomp.h\"")
        r1_hook(src "${anchor}" "${anchor}\n${header}\nextern \"C\" const func_entry menu_function_table[];\nextern \"C\" const uint64_t menu_function_table_count;\n#define function_table (r1_handover::menu() ? menu_function_table : function_table)\n#define function_table_count (r1_handover::menu() ? menu_function_table_count : function_table_count)")
        string(FIND "${src}" "        const char* boot_path = getenv(\"PS3_BOOT_PATH\");" start)
        string(FIND "${src}" "        /* Reserve entry arguments" end)
        set(body [=[
        const auto& packet = r1_handover::boot;
        const char* argp[32] = {packet.path};
        const char* envp_s[32] = {};
        uint32_t argc_n = 1, envc_n = packet.envc, xdata_len = packet.size;
        for (uint32_t i = 0; i < packet.argc; ++i) argp[argc_n++] = packet.args[i];
        for (uint32_t i = 0; i < envc_n; ++i) envp_s[i] = packet.env[i];
        uint64_t base = (stack_top & ~uint64_t(0x1F)) - xdata_len;
        for (uint32_t i = 0; i < xdata_len; ++i) vm_write8(uint32_t(base + i), packet.data[i]);

]=])
        set_property(SOURCE "${dual}/ppu_loader.cpp" PROPERTY INCLUDE_DIRECTORIES
            "${R1_CE_ROOT}/runtime/ppu" "${R1_CE_ROOT}/include")
    endif()
    if(unit STREQUAL "stubs" OR unit STREQUAL "ppu_loader")
        if(start LESS 0 OR end LESS_EQUAL start)
            message(FATAL_ERROR "Handover boundaries changed: ${unit}")
        endif()
        string(SUBSTRING "${src}" 0 ${start} prefix)
        string(SUBSTRING "${src}" ${end} -1 suffix)
        set(src "${prefix}${body}${suffix}")
    endif()
    file(CONFIGURE OUTPUT "${dual}/${unit}.cpp" CONTENT "@src@" @ONLY)
    list(REMOVE_ITEM play_sources "${original}")
    list(APPEND play_sources "${dual}/${unit}.cpp")
endforeach()
