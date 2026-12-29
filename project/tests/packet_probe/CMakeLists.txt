cmake_minimum_required(VERSION 3.22)
project(R1PacketProbe LANGUAGES C CXX)
set(R1_NATIVE_CE_GAME OFF CACHE BOOL "" FORCE)
option(R1_D24_GPU_ONLY "Standalone headless depth readback without packet changes" OFF)
if(R1_D24_GPU_ONLY)
    set(R1_CE_CONSTANT_BARRIER OFF CACHE BOOL "" FORCE)
else()
    set(R1_CE_CONSTANT_BARRIER ON CACHE BOOL "" FORCE)
endif()
set(R1_CE_D24_ROUND ON CACHE BOOL "" FORCE)
add_subdirectory(../native_ce offline EXCLUDE_FROM_ALL)

# Only this standalone project substitutes the two instrumented translation units.
set(gen "${CMAKE_CURRENT_BINARY_DIR}/offline/r1_native_ce_video")
file(READ "${gen}/rsx_vulkan_encode.inc" encode)
string(FIND "${encode}" "static const char kHelperPackPS[]" pack)
string(FIND "${encode}" "static const char kHelperCopyPS[]" after_pack)
if(pack LESS 0 OR after_pack LESS_EQUAL pack)
    message(FATAL_ERROR "Missing Vulkan depth helper")
endif()
math(EXPR pack_length "${after_pack}-${pack}")
string(SUBSTRING "${encode}" ${pack} ${pack_length} shader)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/depth_shader.inc" CONTENT "@shader@" @ONLY)
get_target_property(units r1_native_ce_video SOURCES)
if(R1_D24_GPU_ONLY)
    list(REMOVE_ITEM units "${gen}/rsx_vulkan_engine.c")
    if(R1_CE_PASS_TRACE)
        if(R1_CE_IMMEDIATE)
            target_compile_definitions(r1_native_ce_video PRIVATE R1_IMMEDIATE_FIXTURE=1)
        endif()
        list(REMOVE_ITEM units "${gen}/cellGcmSys.c" "${gen}/rsx_draw_engine.c")
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/nv_methods.c" CONTENT
            "#include \"${gen}/cellGcmSys.c\"\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/nv_methods.inc\"\n" @ONLY)
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/nv_surface.c" CONTENT
            "#include \"${gen}/rsx_draw_engine.c\"\nu32 fixture_rt(u32 off,u32 pitch) {
                u32 i = eng_surface_get(0,off,1280,720,RSX_BE_FMT_R8G8B8A8,pitch,0);
                return i == ENG_INVALID ? 0 : g.surfaces[i].handle;
            }
            void fixture_rejected_draw(void) {
                const u32 prim = g.rsx.current_primitive, packets = dc.n_packets;
                g.rsx.current_primitive = 0;
                dc.n_packets = 0;
                sink_end(NULL, &g.rsx);
                dc.n_packets = 1;
                sink_end(NULL, &g.rsx);
                g.rsx.current_primitive = prim;
                dc.n_packets = packets;
            }
            #ifdef R1_IMMEDIATE_FIXTURE
            #include \"${CMAKE_CURRENT_SOURCE_DIR}/immediate_test.inc\"
            #endif" @ONLY)
        list(APPEND units "${CMAKE_CURRENT_BINARY_DIR}/nv_methods.c" "${CMAKE_CURRENT_BINARY_DIR}/nv_surface.c")
    endif()
    set_property(TARGET r1_native_ce_video PROPERTY SOURCES "${units}")
    file(READ "${R1_CE_ROOT}/libs/video/rsx_vulkan_encode.inc" original)
    string(FIND "${original}" "static const char kHelperCopyPS[]" end_old)
    string(FIND "${original}" "static const char kHelperPackPS[]" start_old)
    math(EXPR length_old "${end_old}-${start_old}")
    string(SUBSTRING "${original}" ${start_old} ${length_old} old_shader)
    string(REPLACE "kHelperPackPS" "originalPackPS" old_shader "${old_shader}")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/depth_fixture.c" CONTENT
        "#include \"${gen}/rsx_vulkan_engine.c\"\n@old_shader@\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/depth_gpu.inc\"\n" @ONLY)
    target_sources(r1_native_ce_video PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/depth_fixture.c")
    get_filename_component(sdk "../../../ps3recomp" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    add_executable(depth_gpu ../native_ce/title_vm.c "${sdk}/runtime/host/host_stubs.c")
    target_include_directories(depth_gpu PRIVATE "${R1_CE_ROOT}/libs/video"
        "${sdk}/runtime/memory" "${sdk}/runtime/ppu" "${sdk}/runtime/spu")
    target_link_libraries(depth_gpu PRIVATE r1_native_callback r1_native_ce_video ps3recomp_runtime
        dbghelp user32 gdi32 winmm mfplat mfreadwrite mfuuid d3dcompiler d3d12 dxgi)
    return()
endif()
list(REMOVE_ITEM units "${gen}/cellGcmSys.c" "${gen}/rsx_draw_engine.c")
set_property(TARGET r1_native_ce_video PROPERTY SOURCES "${units}")
target_sources(r1_native_ce_video PRIVATE probe.c engine.c)
target_include_directories(r1_native_ce_video BEFORE PRIVATE "${gen}" "${CMAKE_CURRENT_BINARY_DIR}")
file(READ "${gen}/cellGcmSys.c" walker)
string(FIND "${walker}" "static int gcm_fifo_packets(u32 put, int max, u32 last_subch)" start)
if(start LESS 0)
    message(FATAL_ERROR "CE packet loop not found")
endif()
string(SUBSTRING "${walker}" ${start} -1 body)
string(FIND "${body}" "\n}" stop)
math(EXPR len "${stop}+2")
string(SUBSTRING "${body}" 0 ${len} body)
string(REPLACE "static int gcm_fifo_packets(" "static int specialized(" body "${body}")
set(anchor "        if (w & 0xA0000003u) break;")
string(FIND "${body}" "${anchor}" at)
if(at LESS 0 OR NOT body MATCHES "return n;")
    message(FATAL_ERROR "CE packet loop changed")
endif()
string(REPLACE "${anchor}" "#include \"specialize.inc\"\n${anchor}" body "${body}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/specialized.inc" CONTENT "@body@" @ONLY)
get_filename_component(sdk "../../../ps3recomp" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(packet_probe ../native_ce/title_vm.c "${sdk}/runtime/host/host_stubs.c")
target_include_directories(packet_probe PRIVATE "${R1_CE_ROOT}/libs/video"
    "${sdk}/runtime/memory" "${sdk}/runtime/ppu" "${sdk}/runtime/spu")
target_link_libraries(packet_probe PRIVATE r1_native_callback r1_native_ce_video ps3recomp_runtime
    dbghelp user32 gdi32 winmm mfplat mfreadwrite mfuuid d3dcompiler d3d12 dxgi)
