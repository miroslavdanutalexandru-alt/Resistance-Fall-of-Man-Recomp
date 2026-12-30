cmake_minimum_required(VERSION 3.22)
project(R1NativeCE LANGUAGES C CXX)

# Standalone offline build only. Never mutate the normal title's SDK target.
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "R1 native CE requires Windows clang-cl")
endif()
set(R1_CE_ROOT "" CACHE PATH "Pinned ps3recomp-ce checkout")
set(R1_CE_TOOLS "" CACHE PATH "Chimera tools/local_port directory")
get_filename_component(sdk "${CMAKE_CURRENT_SOURCE_DIR}/../../../ps3recomp" ABSOLUTE)
if(NOT R1_CE_ROOT OR NOT R1_CE_TOOLS)
    message(FATAL_ERROR "Set R1_CE_ROOT and R1_CE_TOOLS for the isolated native build")
endif()
set(IE_NATIVE_CE_SOURCE "${R1_CE_ROOT}" CACHE PATH "" FORCE)
include("${R1_CE_TOOLS}/native_ce_host.cmake")

set(R1_CHIMERA_ROOT "" CACHE PATH "" FORCE)
set(PS3RECOMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
include(ce_movie.cmake)
add_subdirectory("${sdk}" title_sdk EXCLUDE_FROM_ALL)
get_target_property(title_sources ps3recomp_runtime SOURCES)
list(FILTER title_sources EXCLUDE REGEX "(^|/)libs/video/|/runtime/spu/spu_workload\\.c$")
set_property(TARGET ps3recomp_runtime PROPERTY SOURCES "${title_sources}")
find_package(Git REQUIRED)
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${R1_CE_ROOT}"
    OUTPUT_VARIABLE pin OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=all -- libs runtime include
    WORKING_DIRECTORY "${R1_CE_ROOT}" OUTPUT_VARIABLE changes COMMAND_ERROR_IS_FATAL ANY)
option(R1_CE_USER_PLAY "Build the interactive Vulkan level host by default" ON)
option(R1_CE_SPU_STOP_FIXTURE "Compile experimental one-way worker and sysutil shutdown adapters" OFF)
set(ce_admit_pin "3d6585f8952b76e187a1409b514c1c41dcf30c04")
set(ce_threading_pins "${ce_admit_pin}"
    "7be2446428cd4225620b6b49f606f7ca4031c381"
    "5f0935ba9c8ecadee0b095c9805602f08d0ab3ed")
if(R1_NATIVE_CE_GAME AND NOT R1_CE_FRONTEND AND R1_CE_USER_PLAY AND changes)
    # Pin the complete shared renderer batch, including untracked headers.
    string(REPLACE "\n" ";" batch "${changes}")
    list(FILTER batch EXCLUDE REGEX "^$")
    list(SORT batch)
    set(manifest "")
    foreach(row IN LISTS batch)
        string(SUBSTRING "${row}" 3 -1 path)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${R1_CE_ROOT}/${path}")
        file(SHA256 "${R1_CE_ROOT}/${path}" digest)
        string(APPEND manifest "${row}:${digest}\n")
    endforeach()
    string(SHA256 batch_id "${manifest}")
    if(pin IN_LIST ce_threading_pins)
        # CE11's reviewed title overlay applied over main's Vulkan inflight changes.
        if(pin STREQUAL ce_admit_pin)
            if(NOT batch_id STREQUAL "eba9d733d1d56f6555393fe71e63c1c6068d3d346e7342e95fdf1ba91eb0df84")
                message(FATAL_ERROR "Unexpected R1 admission overlay: ${batch_id}")
            endif()
        elseif(NOT batch_id STREQUAL "c95b8891816b32cb31dad7a48fadae48edbb1bc7ffbe7551664fbdcc1abbae67")
            message(FATAL_ERROR "Unexpected R1 threading overlay: ${batch_id}")
        endif()
        set(changes "")
    elseif(batch_id STREQUAL "0dab635dbd5225b9af2c8e3039534d9a736a720d27f4b801b20881973da468e5" OR
       batch_id STREQUAL "cc96f299e3a14b155239fa87d24baf24a1988cbb40f35f8046a5c94f0459c89e" OR
       batch_id STREQUAL "9868de269ec91e25cf01841d398632591553b3e189718645b4e90bd797b7a4b6")
        set(changes "")
    endif()
endif()
if(R1_NATIVE_CE_GAME AND NOT R1_CE_FRONTEND AND R1_CE_USER_PLAY AND changes)
    file(SHA256 "${R1_CE_ROOT}/libs/input/cellPad.c" pad_c)
    file(SHA256 "${R1_CE_ROOT}/libs/input/cellPad.h" pad_h)
    file(SHA256 "${R1_CE_ROOT}/libs/input/pad_host_state.h" pad_state)
    if(pad_c STREQUAL "27f292a4ff58c76dd1a078efc065bef69dddec6560475af85384910ebe01899a" AND
       pad_h STREQUAL "891360b0aff035e407f87465c8c8969b864bf2e4495b409ed33261ada6b02902" AND
       pad_state STREQUAL "d65c65d7dd35981a177f4f64d6de742f4253d1b71e0f2d68347684770f47e30c")
        string(REPLACE " M libs/input/pad_host_state.h\n" "" changes "${changes}")
        string(REPLACE " M libs/input/cellPad.c\n" "" changes "${changes}")
        string(REPLACE " M libs/input/cellPad.h\n" "" changes "${changes}")
    endif()
    macro(review_video name status expected)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${R1_CE_ROOT}/libs/video/${name}")
        file(SHA256 "${R1_CE_ROOT}/libs/video/${name}" actual)
        if(actual STREQUAL "${expected}")
            string(REPLACE "${status} libs/video/${name}\n" "" changes "${changes}")
        endif()
    endmacro()
    review_video(rsx_draw_engine.c " M" 58a65ccddffe348f7138ebe0ef4efaabd320216d1115563134e89bcc67116aed)
    review_video(rsx_fp_decompiler.c " M" 95aa0cd02cf095e2f9f14efb65f9207bf44dc954e458f20adb136143cafff96a)
    review_video(rsx_vulkan_engine.c " M" 47e5cf59d9ae4cb96912945bbcf5267e0f82a9aa126b960fe5c15fe96ae767af)
    review_video(rsx_vulkan_encode.inc " M" 9b9e032919207d6a16ad2b34bf01c797e1913bab28d5c3f35a3a298df858bd49)
    review_video(rsx_vulkan_pipeline_list.inc " M" 5ffce723d8626a8e1747b746182757e2fec6ea93c7d3a6191135ed9c42364b61)
    review_video(rsx_vulkan_driver_cache.inc "??" a0194c006ca120ff3991f75132566a130b4c54dc50e0da325e068801e1b44639)
endif()
if((NOT pin STREQUAL "e8d2bd077277ad38ea731c3dd93b124a33917b78" AND NOT pin IN_LIST ce_threading_pins) OR changes)
    message(FATAL_ERROR "Expected pinned CE e8d2bd07, 7be24464, 5f0935ba or 3d6585f8")
endif()
if(pin IN_LIST ce_threading_pins AND R1_CE_USER_PLAY AND NOT batch_id)
    message(FATAL_ERROR "CE ${pin} requires the reviewed R1 input and video overlay")
endif()
if(pin STREQUAL "5f0935ba9c8ecadee0b095c9805602f08d0ab3ed" OR pin STREQUAL ce_admit_pin)
    # title_sdk owns this target, so CE's top-level runtime options are not inherited.
    option(PS3RECOMP_RUNTIME_FAST_FLAGS "Use CE release inlining, global and C TLS optimizations" ON)
    if(PS3RECOMP_RUNTIME_FAST_FLAGS)
        target_compile_options(ps3recomp_runtime PRIVATE
            "$<$<NOT:$<CONFIG:Debug>>:/Gw;/Ob2>"
            "$<$<AND:$<NOT:$<CONFIG:Debug>>,$<COMPILE_LANGUAGE:C>>:/Zc:tlsGuards->")
    endif()
endif()

# The shared host selector is R2/R3-specific. Compose only R1's pinned CE units.
set(glsl "${CE_DEPS}/chimera_glslang-src")
set(vk "${CE_DEPS}/chimera_host_vk_headers-src/include")
if(NOT EXISTS "${vk}/vulkan/vulkan.h" OR NOT EXISTS "${glsl}/SPIRV/GlslangToSpv.h")
    message(FATAL_ERROR "CE_DEPS must contain offline Vulkan-Headers and glslang")
endif()
include("${R1_CE_TOOLS}/host_glslang.cmake")
set(FETCHCONTENT_SOURCE_DIR_CHIMERA_GLSLANG "${glsl}")
set(FETCHCONTENT_FULLY_DISCONNECTED ON)
chimera_host_glslang()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/compat/glslang/SPIRV/GlslangToSpv.h"
    CONTENT "#include <SPIRV/GlslangToSpv.h>\n")
set(video "${R1_CE_ROOT}/libs/video")
file(GLOB sources CONFIGURE_DEPENDS "${video}/*.c")
set(walker "${video}/cellGcmSys.c")
list(REMOVE_ITEM sources "${walker}" "${video}/rsx_vulkan_backend.c" "${video}/rsx_null_backend.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${walker}")
file(READ "${walker}" original)
chimera_native_ce_get(original patched)
native_ce_diagnostics(r1_native_ce_video "${video}" patched)
chimera_native_ce_gcm_extensions(patched patched)
# GCM_FLIP_TRAILER (flip_trailer.inc): the end-of-kick label release after a flip, in the same drain pass.
include(source_hook.cmake)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/flip_trailer.inc")
r1_hook(patched "/* The diagnostic switches below are tested on every drain pass"
    "#include \"${CMAKE_CURRENT_SOURCE_DIR}/flip_trailer.inc\"\n/* The diagnostic switches below are tested on every drain pass")
r1_hook(patched "{ why = \"flip\"; break; }" "{ r1_flip_trailer_release(put); why = \"flip\"; break; }")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/r1_native_ce_video")
option(R1_NATIVE_CE_GAME "Link the lifted R1 game without launching it" OFF)
option(R1_CE_D24_ROUND "Preserve the D24 endpoint when sampling packed depth" ${R1_NATIVE_CE_GAME})
option(R1_CE_PASS_TRACE "Sample one headless frame after the first control grab" OFF)
option(R1_CE_IMMEDIATE "Capture R1 register vertices at position completion" ${R1_NATIVE_CE_GAME})
if(R1_CE_D24_ROUND OR R1_CE_PASS_TRACE)
    set(encode "${video}/rsx_vulkan_encode.inc")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${encode}")
    file(READ "${encode}" vk_source)
endif()
if(R1_CE_D24_ROUND)
    # Adding half a unit in fp32 rounds odd D24 codes up in the upper half,
    # including 0xffffff -> 0x1000000, which packs as zero.
    set(old "uint(saturate(dsrc.Load(int3(i.pos.xy, 0))) * 16777215.0 + 0.5)")
    set(new "uint(round(saturate(dsrc.Load(int3(i.pos.xy, 0))) * 16777215.0))")
    string(FIND "${vk_source}" "${old}" pack_at)
    string(FIND "${vk_source}" "uint(scaled) + (frac(scaled) >= 0.5 ? 1u : 0u)" shared_round)
    if(pack_at LESS 0 AND shared_round LESS 0)
        message(FATAL_ERROR "CE packed depth helper changed")
    endif()
    string(REPLACE "${old}" "${new}" vk_source "${vk_source}")
endif()
if(R1_CE_PASS_TRACE OR R1_CE_IMMEDIATE)
    include(source_hook.cmake)
endif()
if(R1_CE_PASS_TRACE)
    include(pass_trace.cmake)
endif()
if(R1_CE_IMMEDIATE)
    if(R1_CE_CONSTANT_BARRIER)
        message(FATAL_ERROR "Keep immediate replay separate from the constant barrier")
    endif()
    include(immediate.cmake)
endif()
if(R1_CE_D24_ROUND OR R1_CE_PASS_TRACE)
    file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_encode.inc" CONTENT "@vk_source@" @ONLY)
    if(R1_CE_HANDOVER)
        include(handoff_fixture/video.cmake)
    else()
        configure_file("${video}/rsx_vulkan_engine.c" "${generated}/rsx_vulkan_engine.c" COPYONLY)
    endif()
    list(REMOVE_ITEM sources "${video}/rsx_vulkan_engine.c")
    list(APPEND sources "${generated}/rsx_vulkan_engine.c")
endif()
# Y13: Vulkan samplers honour SET_TEXTURE_BORDER_COLOR (OLD RSX_BORDER_COLOR); RSX_BORDER_COLOR=0 = old.
option(R1_CE_BORDER_COLOR "Vulkan samplers use the guest border colour class" ON)
if(R1_CE_BORDER_COLOR)
    include(source_hook.cmake)
    if(R1_CE_D24_ROUND OR R1_CE_PASS_TRACE)
        file(READ "${generated}/rsx_vulkan_engine.c" vk_engine)
    else()
        file(READ "${video}/rsx_vulkan_engine.c" vk_engine)
        list(REMOVE_ITEM sources "${video}/rsx_vulkan_engine.c")
        list(APPEND sources "${generated}/rsx_vulkan_engine.c")
    endif()
    set(slot "static int eng_sampler_slot(const rsx_be_sampler_desc* d, int aniso_ok)")
    r1_hook(vk_engine "${slot}" "#include \"${CMAKE_CURRENT_SOURCE_DIR}/r1_border.h\"\n${slot}")
    r1_hook(vk_engine "| ((u64)(u32)(d->max_lod * 256.0f) << 32);"
        "| ((u64)(u32)(d->max_lod * 256.0f) << 32)\n                  | ((u64)r1_border_class(d->border, r1_border_on()) << 61);")
    r1_hook(vk_engine "    si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;"
        "    si.borderColor = r1_border_apply(r1_border_class(d->border, r1_border_on()),\n                                     &si.addressModeU, &si.addressModeV, &si.addressModeW);")
    file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_engine.c" CONTENT "@vk_engine@" @ONLY)
    add_executable(test_y13_border test_y13_border.c)
    target_include_directories(test_y13_border PRIVATE "${vk}")
    add_test(NAME r1_y13_border COMMAND test_y13_border "${video}/rsx_draw_engine.c" "${generated}/rsx_vulkan_engine.c")
    set(y_engine "${generated}/rsx_vulkan_engine.c")
elseif(R1_CE_D24_ROUND OR R1_CE_PASS_TRACE)
    set(y_engine "${generated}/rsx_vulkan_engine.c")
else()
    set(y_engine "${video}/rsx_vulkan_engine.c")
endif()
# C1/C2/C33/C34: R1's PC window rules (project/r1_ce_window.c) see the engine window's messages first.
# The filter stays NULL in the headless harness.
include(source_hook.cmake)
file(READ "${y_engine}" vk_engine)
if(y_engine STREQUAL "${video}/rsx_vulkan_engine.c")
    list(REMOVE_ITEM sources "${video}/rsx_vulkan_engine.c")
    list(APPEND sources "${generated}/rsx_vulkan_engine.c")
endif()
set(proc "static LRESULT CALLBACK eng_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)")
r1_hook(vk_engine "${proc}"
    "int (*volatile r1_window_filter)(void*, unsigned, uintptr_t, intptr_t, intptr_t*);\n${proc}")
set(mouse "    /* The mouse, for a port played with it (rsx_host_mouse.h); and Escape,")
r1_hook(vk_engine "${mouse}" "    { intptr_t r1r = 0;
      int (*r1f)(void*, unsigned, uintptr_t, intptr_t, intptr_t*) = r1_window_filter;
      if (r1f && r1f(hwnd, msg, (uintptr_t)wp, (intptr_t)lp, &r1r)) return (LRESULT)r1r; }\n${mouse}")
# V20: OLD's RSX_RESIZABLE style (also eng_display_reload's, in the same file) and RSX_MONITOR /
# RSX_WINDOW_REMEMBER place for the windowed window (project/r1_ce_window.c); NULL = CE's own.
set(create "static HWND eng_create_window(u32 width, u32 height, const char* title)")
set(v20_style [=[
unsigned long (*volatile r1_window_style)(unsigned long);
void (*volatile r1_window_place)(int*, int*, int*, int*);
static DWORD r1_ws_overlapped(void)
{
    unsigned long (*f)(unsigned long) = r1_window_style;
    return f ? (DWORD)f(0x00CF0000ul) : 0x00CF0000ul;
}
#undef WS_OVERLAPPEDWINDOW
#define WS_OVERLAPPEDWINDOW r1_ws_overlapped()
]=])
r1_hook(vk_engine "${create}" "${v20_style}${create}")
set(adjust "    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);")
set(v20_place [=[
    int r1x = CW_USEDEFAULT, r1y = CW_USEDEFAULT, r1w = wr.right - wr.left, r1h = wr.bottom - wr.top;
    { void (*r1p)(int*, int*, int*, int*) = r1_window_place; if (r1p) r1p(&r1x, &r1y, &r1w, &r1h); }]=])
r1_hook(vk_engine "${adjust}" "${adjust}\n${v20_place}")
r1_hook(vk_engine "CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top," "r1x, r1y, r1w, r1h,")
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_engine.c" CONTENT "@vk_engine@" @ONLY)
set(y_engine "${generated}/rsx_vulkan_engine.c")
add_executable(test_r1_window test_r1_window.c)
target_include_directories(test_r1_window PRIVATE "${R1_CE_ROOT}/libs/input" "${R1_CE_ROOT}/include")
target_compile_definitions(test_r1_window PRIVATE _CRT_SECURE_NO_WARNINGS
    "R1_WINDOW_SRC=\"${CMAKE_CURRENT_SOURCE_DIR}/../../r1_ce_window.c\"")
target_link_libraries(test_r1_window PRIVATE user32 gdi32)
add_test(NAME r1_window COMMAND test_r1_window "${y_engine}")
# V18: F10 opens OLD's PC menu (r1_ce_pcmenu.inc); RFOM_MENU_PC=0 = the quit prompt alone
add_test(NAME r1_window_menu_off COMMAND test_r1_window "${y_engine}" off)
# Y16: odd-sized BC (HUD/menu DXT) stays exact on the Vulkan engine; OLD's D3D12 RGBA8 path is not needed.
add_executable(test_y16_bc_unaligned test_y16_bc_unaligned.c "${video}/rsx_texture_layout.c")
target_include_directories(test_y16_bc_unaligned PRIVATE "${video}" "${R1_CE_ROOT}/include")
add_test(NAME r1_y16_bc_unaligned COMMAND test_y16_bc_unaligned "${y_engine}" "${video}/rsx_vulkan_encode.inc")
# Y17: fog/soft particles read the zeta as A8R8G8B8 in draw order (OLD RSX_ZETA_AS_COLOR) via CE's
# packed depth copy; RSX_NO_DEPTH_AS_COLOR=1 turns it off.
add_executable(test_y17_zeta_color test_y17_zeta_color.c "${video}/rsx_texture_layout.c")
target_include_directories(test_y17_zeta_color PRIVATE "${video}" "${R1_CE_ROOT}/include")
add_test(NAME r1_y17_zeta_color COMMAND test_y17_zeta_color
    "${video}/rsx_draw_engine.c" "${video}/rsx_vulkan_encode.inc" "${y_engine}")
# C27: S1/CMP vertex attributes normalised as OLD RSX_VTX_EXACT (r1_vtx_exact.h) on every CE fetch
# path; RSX_VTX_EXACT=0 turns it off.
set(vc_src "${video}/rsx_vertex_compact.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${vc_src}" "${CMAKE_CURRENT_SOURCE_DIR}/r1_vtx_exact.h")
file(READ "${vc_src}" vcompact)
r1_hook(vcompact "#include \"rsx_vertex_compact.h\""
    "#include \"rsx_vertex_compact.h\"\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/r1_vtx_exact.h\"")
r1_hook(vcompact "            out[component] = value / 32767.0f;" "            out[component] = r1_vtx_s1(value);")
r1_hook(vcompact "            out[0] = (float)x / 1023.0f;" "            r1_vtx_cmp(x, y, z, out);")
r1_hook(vcompact "            out[1] = (float)y / 1023.0f;" "")
r1_hook(vcompact "            out[2] = (float)z / 511.0f;" "")
set(vc_sse "    return _mm_add_ps(_mm_mul_ps(x, _mm_set1_ps(0x1p-15f)),")
r1_hook(vcompact "${vc_sse}" "    if (r1_vtx_exact())
        return _mm_div_ps(_mm_add_ps(x, _mm_set1_ps(0.5f)), _mm_set1_ps(32767.5f));\n${vc_sse}")
set(vc_neon "    return vaddq_f32(vmulq_f32(x, vdupq_n_f32(0x1p-15f)),")
r1_hook(vcompact "${vc_neon}" "    if (r1_vtx_exact())
        return vdivq_f32(vaddq_f32(x, vdupq_n_f32(0.5f)), vdupq_n_f32(32767.5f));\n${vc_neon}")
r1_hook(vcompact "v[c] = (s16)((src[c * 2] << 8) | src[c * 2 + 1]) / 32767.0f)"
    "v[c] = r1_vtx_s1((s16)((src[c * 2] << 8) | src[c * 2 + 1])))")
r1_hook(vcompact "v[c] = (s16)rsx_fa_be16(s + c * 2) / 32767.0f;" "v[c] = r1_vtx_s1((s16)rsx_fa_be16(s + c * 2));")
r1_hook(vcompact "v[0] = (float)x / 1023.0f; v[1] = (float)y / 1023.0f; v[2] = (float)z / 511.0f; v[3] = 1.0f;"
    "r1_vtx_cmp(x, y, z, v); v[3] = 1.0f;")
string(FIND "${vcompact}" "32767.0f" vc_left)
string(FIND "${vcompact}" "1023.0f" vc_left2)
if(NOT vc_left EQUAL -1 OR NOT vc_left2 EQUAL -1)
    message(FATAL_ERROR "C27: CE rsx_vertex_compact.c has an unhooked S1/CMP divide")
endif()
file(CONFIGURE OUTPUT "${generated}/rsx_vertex_compact.c" CONTENT "@vcompact@" @ONLY)
list(REMOVE_ITEM sources "${vc_src}")
list(APPEND sources "${generated}/rsx_vertex_compact.c")
foreach(v IN ITEMS scalar sse)
    add_executable(test_r1_vtx_exact_${v} test_r1_vtx_exact.c "${generated}/rsx_vertex_compact.c" "${video}/rsx_dispatch.c")
    target_include_directories(test_r1_vtx_exact_${v} PRIVATE "${video}" "${R1_CE_ROOT}/include")
    target_compile_definitions(test_r1_vtx_exact_${v} PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(v STREQUAL "sse")
        target_compile_options(test_r1_vtx_exact_${v} PRIVATE $<IF:$<C_COMPILER_FRONTEND_VARIANT:MSVC>,/arch:AVX2,-mavx2>)
    endif()
    add_test(NAME r1_vtx_exact_${v} COMMAND test_r1_vtx_exact_${v} 1)
    add_test(NAME r1_vtx_exact_${v}_off COMMAND test_r1_vtx_exact_${v} 0)
    set_tests_properties(r1_vtx_exact_${v}_off PROPERTIES ENVIRONMENT RSX_VTX_EXACT=0)
endforeach()
option(R1_CE_CONSTANT_BARRIER "Split complete R1 lists before mid-draw transform writes" OFF)
if(R1_CE_CONSTANT_BARRIER AND (R1_CE_PASS_TRACE OR (R1_NATIVE_CE_GAME AND R1_CE_D24_ROUND)))
    message(FATAL_ERROR "Keep the constant barrier separate from R1 depth and pass diagnostics")
endif()
if(R1_CE_CONSTANT_BARRIER)
    file(READ "${generated}/rsx_draw_engine.c" engine)
    set(anchor "void rsx_draw_engine_method(u32 method, u32 arg)\n{")
    string(FIND "${engine}" "${anchor}" entry)
    if(entry LESS 0)
        message(FATAL_ERROR "CE draw method entry changed")
    endif()
    foreach(op IN ITEMS method upload_run)
        string(REPLACE "rsx_dispatch_${op}(&g.rsx," "r1_dispatch_${op}(&g.rsx," engine "${engine}")
    endforeach()
    string(REPLACE "${anchor}" "#include \"${CMAKE_CURRENT_SOURCE_DIR}/constant_barrier.inc\"\n${anchor}" engine "${engine}")
    file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
endif()
option(R1_CE_BATCH_PACKETS "Compile opt-in R1 FIFO packet experiments" ON)
if(R1_CE_BATCH_PACKETS)
    include(source_hook.cmake)
    file(READ "${generated}/rsx_draw_engine.c" engine)
    # Keep INLINE_ARRAY on CE's default CALL case unless the entire run fits.
    # The class is assigned only after CE's diagnostic/RSX_METHOD_RUNS gates.
    r1_hook(engine "ENG_RUN_BATCH, ENG_RUN_CALL };" "ENG_RUN_BATCH, ENG_RUN_CALL, R1_RUN_INLINE };")
    r1_hook(engine "s_run_class[m >> 2] = c;"
        "if (m == 0x1818u && !s_method_watch[m >> 2]) c = R1_RUN_INLINE;
        s_run_class[m >> 2] = c;")
    set(entry "void rsx_draw_engine_method_run(u32 method, u32 step, u32 count, const u8* be)\n{")
    r1_hook(engine "${entry}" "#include \"${CMAKE_CURRENT_SOURCE_DIR}/ce_packets.h\"\n${entry}")
    set(run "    const u32 inc = step ? 1u : 0u;\n    u32 idx = idx0;")
    r1_hook(engine "${run}" "    if (!step && count > 1 &&
        (s_run_class[idx0] == ENG_RUN_BATCH || s_run_class[idx0] == R1_RUN_INLINE)) {
        static int quick = -1, indexed;
        if (quick < 0) {
            const char* q = getenv(\"R1_CHIMERA_QUICK_RUNS\");
            const char* i = getenv(\"R1_CHIMERA_INDEX_PACKETS\");
            quick = q && !strcmp(q, \"1\");
            indexed = i && !strcmp(i, \"1\");
        }
        if (r1_ce_batches(&g.rsx, method, step, count, be, quick, indexed)) return;
    }
${run}")
    file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
    add_executable(test_ce_packets test_ce_packets.c "${video}/rsx_dispatch.c")
    target_include_directories(test_ce_packets PRIVATE "${video}" "${R1_CE_ROOT}/include")
    add_test(NAME r1_ce_packets COMMAND test_ce_packets)
endif()
# C21: SET_WINDOW_OFFSET moves the viewport, scissor and clear rectangle (OLD RSX_WINDOW_OFFSET,
# r1_window_offset.h); RSX_WINDOW_OFFSET=0 ignores it.
include(source_hook.cmake)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/r1_window_offset.h")
file(READ "${generated}/rsx_draw_engine.c" engine)
set(wo_fn "static int eng_scissor_written_empty(u32 hr, u32 vr)")
r1_hook(engine "${wo_fn}" "#include \"${CMAKE_CURRENT_SOURCE_DIR}/r1_window_offset.h\"\n${wo_fn}")
r1_hook(engine "    const u32 gx = hr & 0xFFFFu, gw = hr >> 16;"
    "    const u32 r1wo = rsx_dsp_reg(&g.rsx, R1_M_WINDOW_OFFSET);
    const u32 gx = (hr & 0xFFFFu) + r1_wo_x(r1wo), gw = hr >> 16;")
r1_hook(engine "    const u32 gy = vr & 0xFFFFu, gh = vr >> 16;"
    "    const u32 gy = (vr & 0xFFFFu) + r1_wo_y(r1wo), gh = vr >> 16;")
r1_hook(engine "    const u32 gx = hr & 0xFFFFu, gw = hr >> 16, gy = vr & 0xFFFFu, gh = vr >> 16;"
    "    const u32 r1wo = rsx_dsp_reg(&g.rsx, R1_M_WINDOW_OFFSET);
    const u32 gx = (hr & 0xFFFFu) + r1_wo_x(r1wo), gw = hr >> 16, gy = (vr & 0xFFFFu) + r1_wo_y(r1wo), gh = vr >> 16;")
r1_hook(engine "    rsx_dsp_get_viewport(&g.rsx, &vp);"
    "    rsx_dsp_get_viewport(&g.rsx, &vp);
    if (vp.scale[0] != 0.0f || vp.translate[0] != 0.0f)
        r1_wo_viewport(rsx_dsp_reg(&g.rsx, R1_M_WINDOW_OFFSET), vp.x, vp.y, vp.w, vp.h,
                       g.surfaces[target].w, g.surfaces[target].h, vp.translate);")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
# The test compiles CE's own (hooked) scissor and clear functions, cut from the generated engine.
string(FIND "${engine}" "${wo_fn}" wo_a)
string(FIND "${engine}" "static void eng_point_row(" wo_b)
string(FIND "${engine}" "static int eng_clear_rect(" wo_c)
string(FIND "${engine}" "static void sink_clear(" wo_d)
if(wo_a LESS 0 OR wo_b LESS wo_a OR wo_c LESS 0 OR wo_d LESS wo_c)
    message(FATAL_ERROR "C21: CE scissor/clear functions moved")
endif()
math(EXPR wo_n1 "${wo_b} - ${wo_a}")
math(EXPR wo_n2 "${wo_d} - ${wo_c}")
string(SUBSTRING "${engine}" ${wo_a} ${wo_n1} wo_part1)
string(SUBSTRING "${engine}" ${wo_c} ${wo_n2} wo_part2)
file(CONFIGURE OUTPUT "${generated}/r1_wo_cut.c" CONTENT "#include <stdlib.h>
#include \"rsx_dispatch.h\"
#include \"${CMAKE_CURRENT_SOURCE_DIR}/r1_window_offset.h\"
#define M_SCISSOR_HORIZONTAL  0x08C0
#define M_SCISSOR_VERTICAL    0x08C4
static struct { rsx_dispatch rsx; } g;
@wo_part1@
@wo_part2@
rsx_dispatch* r1_wo_rsx(void) { return &g.rsx; }
void r1_wo_scissor(u32 w, u32 h, u32 out[4]) { eng_scissor_rect(w, h, out); }
int r1_wo_clear(const rsx_dsp_surface* sf, u32 w, u32 h, u32 out[4]) { return eng_clear_rect(sf, w, h, out, 1); }
" @ONLY)
add_executable(test_r1_window_offset test_r1_window_offset.c "${generated}/r1_wo_cut.c")
target_include_directories(test_r1_window_offset PRIVATE "${video}" "${R1_CE_ROOT}/include")
target_compile_definitions(test_r1_window_offset PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_window_offset COMMAND test_r1_window_offset 1 "${generated}/rsx_draw_engine.c")
add_test(NAME r1_window_offset_off COMMAND test_r1_window_offset 0 "${generated}/rsx_draw_engine.c")
set_tests_properties(r1_window_offset_off PROPERTIES ENVIRONMENT RSX_WINDOW_OFFSET=0)
# OLD occlusion-report rule: R1's ZPASS reports go to main memory, which the walker answers with 0xFFFF
# itself (as OLD did), so the draw engine opens no Vulkan query and 0x1D70 never waits for the GPU
# (r1_query_old.h); RFOM_QUERY_OLD=0 measures again (CE).
set(qo_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_query_old.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${qo_h}")
file(READ "${generated}/rsx_draw_engine.c" engine)
set(qo_entry "void rsx_draw_engine_method(u32 method, u32 arg)")
set(qo_gate "    if (m == 0x17C8u && arg == 1u && g.be->query_begin && !r1_query_old()) {")
r1_hook(engine "${qo_entry}" "#include \"${qo_h}\"\n${qo_entry}")
r1_hook(engine "    if (m == 0x17C8u && arg == 1u && g.be->query_begin) {" "${qo_gate}")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
# The test runs CE's own hooked query block, cut from the generated engine.
set(qo_end "        g.q_unflushed = 0;")
string(FIND "${engine}" "${qo_gate}" qo_a)
string(SUBSTRING "${engine}" ${qo_a} -1 qo_rest)
string(FIND "${qo_rest}" "${qo_end}" qo_b)
if(qo_b LESS 0)
    message(FATAL_ERROR "R1 query rule: CE's query block moved")
endif()
string(SUBSTRING "${qo_rest}" ${qo_b} -1 qo_tail)
string(FIND "${qo_tail}" "}" qo_close)
math(EXPR qo_n "${qo_b} + ${qo_close} + 1")
string(SUBSTRING "${qo_rest}" 0 ${qo_n} qo_part)
file(CONFIGURE OUTPUT "${generated}/r1_query_cut.c" CONTENT "#include <stdlib.h>
#include \"rsx_draw_engine.h\"
#define R1_QUERY_FIXTURE
#include \"${qo_h}\"
static struct { const r1q_be* be; u32 q_cur, q_attempts, q_draws, q_unflushed; } g;
static int g_rsx_query_nosync = -1;
void r1q_set_be(const r1q_be* be) { g.be = be; g.q_cur = g.q_attempts = g.q_draws = g.q_unflushed = 0; }
void r1q_draw(void) { if (g.q_cur && g.be->query_set) { g.be->query_set(g.be->user, g.q_cur); g.q_draws++; } }
void r1q_not_drawn(void) { if (g.q_cur) g.q_attempts++; }
unsigned r1q_fence_reason(void) { return RSX_BE_FLUSH_QUERY_FENCE; }
void r1q_method(u32 m, u32 arg)
{
@qo_part@
}
" @ONLY)
add_executable(test_r1_query_old test_r1_query_old.c "${generated}/r1_query_cut.c")
target_include_directories(test_r1_query_old PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${video}" "${R1_CE_ROOT}/include")
target_compile_definitions(test_r1_query_old PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_query_old COMMAND test_r1_query_old 1 "${generated}/cellGcmSys.c")
add_test(NAME r1_query_old_off COMMAND test_r1_query_old 0 "${generated}/cellGcmSys.c")
set_tests_properties(r1_query_old_off PROPERTIES ENVIRONMENT RFOM_QUERY_OLD=0)
# C25: LINE_SMOOTH_ENABLE draws smooth lines (OLD RSX_LINE_AA -> AntialiasedLineEnable) via
# VK_*_line_rasterization RECTANGULAR_SMOOTH where the device has smoothLines (r1_line_aa.h);
# RSX_LINE_AA=0 turns it off.
set(la_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_line_aa.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${la_h}")
file(READ "${generated}/rsx_draw_engine.c" engine)
set(la_dec "void rsx_draw_engine_decode_render_state(const rsx_dispatch* rsx,")
r1_hook(engine "${la_dec}" "#include \"${la_h}\"\n${la_dec}")
set(la_mrt "    rs->blend_mrt      = rsx_dsp_reg(rsx, 0x036C) & 0xEu;")
r1_hook(engine "${la_mrt}" "${la_mrt}\n    rs->blend_mrt |= r1_line_aa_bit(rsx_dsp_reg(rsx, R1_M_LINE_SMOOTH));")
r1_hook(engine "u32 block[WORDS], depth[3], cull[4], zctl, surface, aa;"
    "u32 block[WORDS], depth[3], cull[4], zctl, surface, aa, r1_ls;")
r1_hook(engine "last.zctl == r[M_ZMIN_MAX_CONTROL >> 2] && last.surface == r[0x0208u >> 2]) {"
    "last.zctl == r[M_ZMIN_MAX_CONTROL >> 2] && last.surface == r[0x0208u >> 2] &&
        last.r1_ls == r[R1_M_LINE_SMOOTH >> 2]) {")
r1_hook(engine "    last.aa = r[M_AA_CONTROL >> 2];"
    "    last.aa = r[M_AA_CONTROL >> 2];\n    last.r1_ls = r[R1_M_LINE_SMOOTH >> 2];")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
file(READ "${y_engine}" vk_engine)
set(la_inc "#include \"rsx_vulkan_driver_cache.inc\"")
r1_hook(vk_engine "${la_inc}" "#include \"${la_h}\"\nstatic int s_r1_smooth_lines;\n${la_inc}")
set(la_rz "    rz.polygonMode = VK_POLYGON_MODE_FILL; rz.lineWidth = 1.0f;")
r1_hook(vk_engine "${la_rz}" "${la_rz}
    VkPipelineRasterizationLineStateCreateInfoEXT r1_ls = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO_EXT };
    if (r1_line_aa_pso(cls, rs->blend_mrt, s_r1_smooth_lines)) {
        r1_ls.lineRasterizationMode = VK_LINE_RASTERIZATION_MODE_RECTANGULAR_SMOOTH_EXT;
        rz.pNext = &r1_ls;
    }")
# V12: OLD RSX_LOD_BIAS / PORT_UPSCALE_LOD_BIAS on every guest sampler (default 0 = OLD without an upscaler)
set(lb_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_lod_bias.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${lb_h}")
set(lb_slot "static int eng_sampler_slot(const rsx_be_sampler_desc* d, int aniso_ok)")
r1_hook(vk_engine "${lb_slot}" "#include \"${lb_h}\"\n${lb_slot}")
r1_hook(vk_engine "    for (u32 i = 0; i < s_samp_count; i++) if (s_samp[i].key == key) return (int)i;"
    "    const float r1lb = r1_lod_bias_total(d->lod_bias, r1_lod_bias_global(), s_props.limits.maxSamplerLodBias);\n    const u64 key_lb = key | r1_lod_bias_keybits(r1lb);   /* V12 */\n    for (u32 i = 0; i < s_samp_count; i++) if (s_samp[i].key == key_lb) return (int)i;")
r1_hook(vk_engine "    si.minLod = d->min_lod;" "    si.minLod = d->min_lod;\n    si.mipLodBias = r1lb;")
r1_hook(vk_engine "    s_samp[s_samp_count].key = key; s_samp[s_samp_count].smp = s;"
    "    s_samp[s_samp_count].key = key_lb; s_samp[s_samp_count].smp = s;")
# V1 phase 4: each draw keeps the object -> clip matrices rsx_dlss_note_draw left for it (rsx_d3d12_engine.c
# eng_record_mv), staged for its motion draw (r1_fsr_vk_gpu.inc r1_fsr_vk_mv_draw)
set(mv_rec "    u32   up_off, up_layer, up_mip, up_w, up_h, up_row_texels, up_rows_texels;")
r1_hook(vk_engine "${mv_rec}" "${mv_rec} u32 r1_mv, r1_mv_off;   /* V1 */")
set(mv_draw "static void eng_draw(void* user, rsx_topology topology, const void* vertices, u32 vertex_count,")
r1_hook(vk_engine "${mv_draw}" "int rsx_dlss_take_mv(float* out40);
static void r1_fsr_vk_record_mv(EngRecord* r)   /* V1 */
{
    float b[40];
    r->r1_mv = 0;
    if (rsx_dlss_take_mv(b) && eng_stage_copy(b, sizeof b, &r->r1_mv_off)) r->r1_mv = 1;
}
${mv_draw}")
r1_hook(vk_engine "    r->vis = s_vis_cur;" "    r->vis = s_vis_cur; r1_fsr_vk_record_mv(r);   /* V1 */")
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_engine.c" CONTENT "@vk_engine@" @ONLY)
if(R1_CE_D24_ROUND OR R1_CE_PASS_TRACE)
    file(READ "${generated}/rsx_vulkan_encode.inc" vk_source)
else()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${video}/rsx_vulkan_encode.inc")
    file(READ "${video}/rsx_vulkan_encode.inc" vk_source)
endif()
r1_hook(vk_source "const char* dext[4]; u32 ndext = 0;" "const char* dext[9]; u32 ndext = 0;")   # C25 + V1
set(la_m5 "    if (s_has_maint5) dext[ndext++] = \"VK_KHR_maintenance5\";")
r1_hook(vk_source "${la_m5}" "    {   const char* r1x = has_ext(ep, ne, \"VK_KHR_line_rasterization\") ? \"VK_KHR_line_rasterization\"
                        : has_ext(ep, ne, \"VK_EXT_line_rasterization\") ? \"VK_EXT_line_rasterization\" : NULL;
        s_r1_smooth_lines = 0;
        if (r1x && r1_line_aa_on()) {
            VkPhysicalDeviceLineRasterizationFeaturesEXT q = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT };
            VkPhysicalDeviceFeatures2 qf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
            qf.pNext = &q;
            vkGetPhysicalDeviceFeatures2(s_phys, &qf);
            if (q.smoothLines) { dext[ndext++] = r1x; s_r1_smooth_lines = 1; }
        }
        fprintf(stderr, \"[rsx engine/vulkan] smooth lines (RSX_LINE_AA): %s\\n\", s_r1_smooth_lines ? \"on\" : \"off\");
    }
${la_m5}")
set(la_e13 "e13.pNext = (s_has_maint5 && fm5.maintenance5) ? &em5 : NULL;")
r1_hook(vk_source "${la_e13}" "${la_e13}
    VkPhysicalDeviceLineRasterizationFeaturesEXT r1_elf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT };
    r1_elf.smoothLines = VK_TRUE;
    if (s_r1_smooth_lines) { if (e13.pNext) em5.pNext = &r1_elf; else e13.pNext = &r1_elf; }")
# V1 phase 2: the device FSR 3.1's Vulkan backend needs (R2's r2aa_extend_device set, only when FSR is configured),
# the GPU half (r1_fsr_vk_gpu.inc: vector pass, FSR dispatch, copy back) and its shutdown.
set(fsr_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_fsr_vk.h")
set(fsr_gpu "${CMAKE_CURRENT_SOURCE_DIR}/r1_fsr_vk_gpu.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${fsr_h}" "${fsr_gpu}")
r1_hook(vk_source "${la_m5}" "${la_m5}
    s_r1_fsr_want = rsx_dlss_vk_wanted();
    if (s_r1_fsr_want) {   /* V1: FSR 3.1 loads these extensions' KHR entry points */
        static const char* const r1_fx[3] = { \"VK_KHR_get_memory_requirements2\", \"VK_KHR_dedicated_allocation\", \"VK_EXT_subgroup_size_control\" };
        for (u32 i = 0; i < 3; i++) if (has_ext(ep, ne, r1_fx[i])) dext[ndext++] = r1_fx[i];
    }")
set(fsr_aniso "    s_has_aniso = f2.features.samplerAnisotropy ? 1 : 0;")
r1_hook(vk_source "${fsr_aniso}" "${fsr_aniso}
    VkPhysicalDeviceVulkan11Features e11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
    s_r1_fsr_dev = 0;
    if (s_r1_fsr_want) {   /* V1: what FSR 3.1's Vulkan backend uses where the device has it */
        VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
        VkPhysicalDeviceFeatures2 q2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        q2.pNext = &f11;
        vkGetPhysicalDeviceFeatures2(s_phys, &q2);
        e2.features.shaderInt16 = f2.features.shaderInt16;
        e2.features.shaderImageGatherExtended = f2.features.shaderImageGatherExtended;
        e2.features.shaderStorageImageExtendedFormats = f2.features.shaderStorageImageExtendedFormats;
        e2.features.shaderStorageImageReadWithoutFormat = f2.features.shaderStorageImageReadWithoutFormat;
        e2.features.shaderStorageImageWriteWithoutFormat = f2.features.shaderStorageImageWriteWithoutFormat;
        e12.shaderFloat16 = f12.shaderFloat16;
        e12.shaderInt8 = f12.shaderInt8;
        e12.shaderSubgroupExtendedTypes = f12.shaderSubgroupExtendedTypes;
        e12.storageBuffer8BitAccess = f12.storageBuffer8BitAccess;
        e11.storageBuffer16BitAccess = f11.storageBuffer16BitAccess;
        e11.uniformAndStorageBuffer16BitAccess = f11.uniformAndStorageBuffer16BitAccess;
        e11.storagePushConstant16 = f11.storagePushConstant16;
        e11.storageInputOutput16 = f11.storageInputOutput16;
        e13.subgroupSizeControl = f13.subgroupSizeControl;
        e13.computeFullSubgroups = f13.computeFullSubgroups;
        e11.pNext = e2.pNext; e2.pNext = &e11;
        s_r1_fsr_dev = f2.features.shaderStorageImageExtendedFormats ? 1 : 0;   /* the vector pass's RG16F storage */
        fprintf(stderr, \"[FSR] Vulkan device: %s\\n\", s_r1_fsr_dev ? \"FSR 3.1's features enabled\" : \"no extended storage formats -- FSR off\");
    }")
r1_hook(vk_source "    eng_list_stop();   /* its workers build into s_pipe */
    if (s_dev) vkDeviceWaitIdle(s_dev);" "    eng_list_stop();   /* its workers build into s_pipe */
    if (s_dev) vkDeviceWaitIdle(s_dev);
    r1_fsr_vk_shutdown();   /* V1 */")
# V1 phase 3: the CPU half ready once the device has FSR's features; FSR right before the first draw that reads
# the finished scene target (rsx_d3d12_engine's eng_dlss_run placement, rsx_dlss_before_draw's rule).
set(fsr_dev "    VKCHECK(vkCreateDevice(s_phys, &dci, NULL, &s_dev), \"vkCreateDevice\");")
r1_hook(vk_source "${fsr_dev}" "${fsr_dev}
    if (s_r1_fsr_want && s_r1_fsr_dev) rsx_dlss_vk_ready(s_scale);   /* V1 */")
set(fsr_rec "        eng_snap_channels_note_write(r);")
r1_hook(vk_source "${fsr_rec}" "${fsr_rec}
        if (r->kind == ENG_REC_DRAW && rsx_dlss_active()) {   /* V1: FSR before the first draw reading the scene */
            u32 r1_tex[RSX_BE_MAX_TEXTURES];
            for (u32 t = 0; t < RSX_BE_MAX_TEXTURES; t++) {
                EngObj* o = r->tex[t] ? eng_owner(r->tex[t]) : NULL;
                r1_tex[t] = o ? (u32)(o - s_obj) + 1 : 0;
            }
            EngObj* r1_rto = r->rt[0] ? eng_owner(r->rt[0]) : NULL;
            if (rsx_dlss_before_draw(r1_rto ? (u32)(r1_rto - s_obj) + 1 : 0, r1_tex, RSX_BE_MAX_TEXTURES))
                r1_fsr_vk_run(rsx_dlss_scene_color(), rsx_dlss_scene_depth(), r1_fsr_vk_mv_take());
        }")
# V1 phase 4: the draw again into the objects' motion target (rsx_d3d12_engine.c: after eng_encode_draw)
r1_hook(vk_source "            eng_encode_draw(r);"
    "            eng_encode_draw(r); if (r->r1_mv && rsx_dlss_active()) r1_fsr_vk_mv_draw(r);   /* V1 */")
string(PREPEND vk_source "#include \"${fsr_h}\"
#include \"${video}/rsx_dlss.h\"
static int s_r1_fsr_want, s_r1_fsr_dev;   /* V1: FSR configured / the device has what FSR 3.1 needs */
int r1_fsr_vk_run(u32 color, u32 depth, int objmv_drawn);
static void r1_fsr_vk_shutdown(void);
static void r1_fsr_vk_mv_draw(const EngRecord* r);
static int r1_fsr_vk_mv_take(void);
")
string(APPEND vk_source "\n#include \"${fsr_gpu}\"\n")
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_encode.inc" CONTENT "@vk_source@" @ONLY)
add_executable(test_r1_line_aa test_r1_line_aa.c)
target_compile_definitions(test_r1_line_aa PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_line_aa COMMAND test_r1_line_aa 1
    "${generated}/rsx_draw_engine.c" "${generated}/rsx_vulkan_engine.c" "${generated}/rsx_vulkan_encode.inc")
add_test(NAME r1_line_aa_off COMMAND test_r1_line_aa 0
    "${generated}/rsx_draw_engine.c" "${generated}/rsx_vulkan_engine.c" "${generated}/rsx_vulkan_encode.inc")
set_tests_properties(r1_line_aa_off PROPERTIES ENVIRONMENT RSX_LINE_AA=0)
# C3: on a stretched (Hor+) present the HUD stays in a centred 16:9 area, full-screen overlays keep
# reaching the edges (OLD RSX_HUD_FIX / RFOM_HUD_169, RFOM_HUD_EDGES; r1_hud169.h). RSX_HUD_FIX=0
# stretches the HUD with the picture; RFOM_HUD_EDGES=0 squeezes every HUD draw.
set(hud_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_hud169.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${hud_h}"
    "${CMAKE_CURRENT_SOURCE_DIR}/r1_vp_cpu.h")
file(READ "${generated}/rsx_draw_engine.c" engine)
set(hud_st "static float s_stretch = 1.0f;")
r1_hook(engine "${hud_st}" "${hud_st}
#include \"${hud_h}\"
static int s_r1_hud_scene;   /* C3: this frame drew a depth-writing display-buffer draw */
static int r1_hud_display(u32 slot)
{
    for (u32 i = 0; i < 8; i++)
        if (g.display_buffers[i].valid && g.display_buffers[i].location == g.surfaces[slot].location &&
            g.display_buffers[i].offset == g.surfaces[slot].offset) return 1;
    return 0;
}
static int r1_hud_samples_target(u32 mask)
{
    for (; mask; mask &= mask - 1u) {
        rsx_dsp_texture t; rsx_dsp_get_texture(&g.rsx, (u32)__builtin_ctz(mask), &t);
        const u32 base = t.format & RSX_TEX_FMT_BASE_MASK & ~(u32)RSX_TEX_FMT_UNNORM;
        if (base == 0x86u || base == 0x87u || base == 0x88u) continue;   /* DXT: never a target's output */
        for (u32 i = 0; i < g.n_surfaces; i++)
            if (g.surfaces[i].handle && g.surfaces[i].location == t.location && g.surfaces[i].offset == t.offset) return 1;
        for (u32 i = 0; i < 8; i++)
            if (g.display_buffers[i].valid && g.display_buffers[i].location == t.location &&
                g.display_buffers[i].offset == t.offset) return 1;
    }
    return 0;
}")
set(hud_epi "    rsx_vp_set_epilogue_branch_bits(xf, rsx_dsp_reg(&g.rsx, 0x1FF8u));")
r1_hook(engine "${hud_epi}" "    float r1_ha = 0.0f, r1_hb = 0.0f;   /* C3 RSX_HUD_FIX: this draw's pixel map X' = a X + b, a = 0 none */
    if (s_stretch > 1.01f && r1_hud169_on() && n_targets == 1 && r1_hud_display(target)) {
        if (rs->depth_write) s_r1_hud_scene = 1;
        else if (s_r1_hud_scene && xf[0] > 0.0f) {
            r1_hud_draw hd;
            hd.fixed = pipeline_is_fixed; hd.n_targets = n_targets;
            hd.depth_write = rs->depth_write; hd.depth_test = rs->depth_test; hd.depth_func = rs->depth_func;
            hd.stencil = rs->stencil_enable; hd.color_mask = rs->color_mask;
            hd.blend = rs->blend_enable; hd.sf_rgb = rs->sf_rgb; hd.df_rgb = rs->df_rgb; hd.eq_rgb = rs->eq_rgb;
            hd.samples_target = 0;
            if (!r1_hud_why(&hd) && !(hd.samples_target = r1_hud_samples_target(tex_mask))) {
                float r1_x0 = 0.0f, r1_x1 = 0.0f;
                int r1_ext = 0;
                if (r1_hud_edges_on() && !dc.n_idx && dc.n_source_refs && dc.n_source_refs <= 12u &&
                    dc.out_verts && dc.layout.stride) {
                    const u8* r1_uc = NULL;
                    u32 r1_n = 0;
                    if (eng_guest_programs(&r1_uc, &r1_n, NULL, NULL) && r1_uc)
                        r1_ext = r1_hud_extent(r1_uc, r1_n, (const float*)g.rsx.constants, dc.out_verts, dc.n_verts,
                                               dc.layout.stride, dc.layout.slot_by_attr, xf, &r1_x0, &r1_x1);
                }
                r1_hud_map(s_stretch, W, r1_ext, r1_x0, r1_x1, &r1_ha, &r1_hb);
                r1_hud_apply_xf(xf, r1_ha, r1_hb, W);
            }
        }
    }
${hud_epi}")
set(hud_sc "        g.be->set_scissor(g.be->user, sx, sy, sw, sh);")
r1_hook(engine "${hud_sc}" "        if (r1_ha != 0.0f && r1_hud_edges_on()) r1_hud_scissor(r1_ha, r1_hb, W, &sx, &sw);
${hud_sc}")
r1_hook(engine "s_depth_draws = 0;" "s_depth_draws = 0;\n    s_r1_hud_scene = 0;")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
add_executable(test_r1_hud169 test_r1_hud169.c)
target_compile_definitions(test_r1_hud169 PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_hud169 COMMAND test_r1_hud169 1 "${generated}/rsx_draw_engine.c")
add_test(NAME r1_hud169_off COMMAND test_r1_hud169 0 "${generated}/rsx_draw_engine.c")
set_tests_properties(r1_hud169_off PROPERTIES ENVIRONMENT RSX_HUD_FIX=0)
add_test(NAME r1_hud169_old_name_off COMMAND test_r1_hud169 0 "${generated}/rsx_draw_engine.c")
set_tests_properties(r1_hud169_old_name_off PROPERTIES ENVIRONMENT RFOM_HUD_169=0)
add_test(NAME r1_hud169_noedges COMMAND test_r1_hud169 2 "${generated}/rsx_draw_engine.c")
set_tests_properties(r1_hud169_noedges PROPERTIES ENVIRONMENT RFOM_HUD_EDGES=0)
# C5: OLD RFOM_MOVIE_VSYNC: movies present with v-sync (FIFO swap chain, rebuilt at movie start/end)
# where 30 fps divides the refresh, the rate is unknown or there are no tearing presents
# (r1_movie_vsync.h); RFOM_MOVIE_VSYNC=0 turns it off.
set(mv_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_movie_vsync.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mv_h}")
file(READ "${generated}/rsx_vulkan_encode.inc" vk_source)
set(mv_sub "static void eng_submit(u32 present_surface, int wait)")
r1_hook(vk_source "${mv_sub}" "#include \"${mv_h}\"
static int s_r1_movie_fifo, s_r1_imm_ok = 1;
static r1_movie_vsync_state s_r1_mvs;
${mv_sub}")
set(mv_pres "    if (present_surface && !s_headless && s_swap) {")
r1_hook(vk_source "${mv_pres}" "    if (present_surface && !s_headless && s_swap) {
        const int r1_mw = r1_movie_vsync_step(&s_r1_mvs, r1_movie_now_ms(), s_vsync, r1_movie_on_screen(),
                                              s_r1_imm_ok, r1_movie_display_period_us);
        if (r1_mw != s_r1_movie_fifo) {
            s_r1_movie_fifo = r1_mw;
            vkDeviceWaitIdle(s_dev);
            if (eng_swapchain_create() != 0) fprintf(stderr, \"[RSX vulkan] could not remake the swap chain\\n\");
        }
    }
${mv_pres}")
set(mv_pm "    if (!s_vsync) {")
r1_hook(vk_source "${mv_pm}" "    s_r1_imm_ok = 0;
    for (u32 r1_i = 0; r1_i < npm; r1_i++) if (pms[r1_i] == VK_PRESENT_MODE_IMMEDIATE_KHR) s_r1_imm_ok = 1;
    if (!s_vsync && !s_r1_movie_fifo) {")
# C5(c): OLD RFOM_MOVIE_PACE: on the VRR movie path an early movie frame waits for its slot (last movie
# present + average period, at most 40% of it) before the present (r1_movie_pace.h); RFOM_MOVIE_PACE=0
# turns it off. Skipped while CE's own pacer (RSX_PRESENT_PACE) is on. OLD's LFC repeats: C5(b) below.
set(mpace_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_movie_pace.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mpace_h}")
r1_hook(vk_source "${mv_sub}" "#include \"${mpace_h}\"
static r1_movie_pace_state s_r1_mpace;
${mv_sub}")
set(mpace_at "        rsx_present_pace();")
r1_hook(vk_source "${mpace_at}" "        r1_movie_pace_frame(&s_r1_mpace, !s_vsync && !s_r1_movie_fifo && s_r1_imm_ok && !s_r1_mvs.notear && !rsx_present_pace_on() && r1_movie_on_screen(),
                            s_r1_mvs.per_us);   /* C5(c) */
${mpace_at}")
# D1: OLD F3 overlay RSX line: rsx_prof_enable / rsx_prof_sample from the Vulkan engine (r1_rsx_prof.h),
# 0.5 s windows of frames/s, draws/frame and encode CPU us/draw; counts only while F3 or the benchmark asks.
set(rprof_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_rsx_prof.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rprof_h}")
r1_hook(vk_source "${mv_sub}" "#include \"${rprof_h}\"
static r1_rsx_prof s_r1_prof;
void rsx_prof_enable(int on) { r1_rsx_prof_set(&s_r1_prof, on); }
int rsx_prof_sample(double* fps, double* draws_per_frame, double* us_per_draw)
{
    return r1_rsx_prof_get(&s_r1_prof, fps, draws_per_frame, us_per_draw);
}
${mv_sub}")
set(rprof_enc "    eng_encode_records();")
r1_hook(vk_source "${rprof_enc}" "    const double r1_prof_t = s_r1_prof.on ? r1_rsx_prof_now_us() : 0.0;   /* D1 */
${rprof_enc}
    if (s_r1_prof.on) {
        u32 r1_nd = 0;
        for (u32 r1_i = 0; r1_i < s_rec_count; r1_i++) r1_nd += s_rec[r1_i].kind == ENG_REC_DRAW;
        r1_rsx_prof_encoded(&s_r1_prof, r1_nd, r1_rsx_prof_now_us() - r1_prof_t);
    }")
set(rprof_pres "        const VkResult pr = vkQueuePresentKHR(s_queue, &pi);")
r1_hook(vk_source "${rprof_pres}" "        if (s_r1_prof.on) r1_rsx_prof_frame(&s_r1_prof, r1_rsx_prof_now_us());   /* D1 */
${rprof_pres}")
# C5(b): OLD RFOM_MOVIE_LFC repeats: on the VRR movie path the final frame is also blitted into a kept
# image, and main.cpp's frame-clock idle wait presents it again at t0 + i * period / k
# (r1_movie_lfc_wait_us / r1_movie_lfc_tick, r1_movie_lfc.h). RFOM_MOVIE_LFC_REPEATS=0 turns them off.
set(lfc_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_movie_lfc.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${lfc_h}")
r1_hook(vk_source "${mv_sub}" "#define R1_LFC_ENGINE
#include \"${lfc_h}\"
${mv_sub}")
set(lfc_blit "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);")
r1_hook(vk_source "${lfc_blit}" "${lfc_blit}
                if (r1_lfc_vrr()) r1_lfc_keep(src, &bl, part);   /* C5(b) */")
r1_hook(vk_source "${rprof_pres}" "${rprof_pres}
        r1_lfc_presented(pr);   /* C5(b) */")
# V2 part A: OLD RFOM_GPU_TIMING=1 "[gputime]" lines: 4 timestamps per command slot (frame start, FSR
# GPU half start / end, frame end) read after the slot's timeline wait (r1_gputime.h). Off by default
# (OLD): no query pool, no stamps.
set(gpt_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_gputime.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${gpt_h}")
set(gpt_decl "int r1_fsr_vk_run(u32 color, u32 depth, int objmv_drawn);")
r1_hook(vk_source "${gpt_decl}" "#define R1_GPUTIME_ENGINE
#include \"${gpt_h}\"
${gpt_decl}")
set(gpt_wait "    fence_wait(s_slot_fence[s_slot]);")
r1_hook(vk_source "${gpt_wait}" "${gpt_wait}
    r1_gpt_harvest();   /* V2 A */")
set(gpt_begin "    vkCmdResetQueryPool(s_cmd, s_qpool[s_slot], 0, ENG_QUERIES_PER_SLOT);")
r1_hook(vk_source "${gpt_begin}" "${gpt_begin}
    r1_gpt_begin();   /* V2 A */")
set(gpt_fsr "r1_fsr_vk_run(rsx_dlss_scene_color(), rsx_dlss_scene_depth(), r1_fsr_vk_mv_take());")
r1_hook(vk_source "${gpt_fsr}" "{ r1_gpt_fsr_stamp(1); ${gpt_fsr} r1_gpt_fsr_stamp(2); }   /* V2 A */")
set(gpt_end "    vkEndCommandBuffer(s_cmd);")
r1_hook(vk_source "${gpt_end}" "    r1_gpt_end();   /* V2 A */
${gpt_end}")
set(gpt_dev "        vkDestroyDevice(s_dev, NULL);")
r1_hook(vk_source "${gpt_dev}" "        r1_gpt_destroy();   /* V2 A */
${gpt_dev}")
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_encode.inc" CONTENT "@vk_source@" @ONLY)
add_executable(test_r1_movie_pace test_r1_movie_pace.c)
target_compile_definitions(test_r1_movie_pace PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_movie_pace COMMAND test_r1_movie_pace 1 "${generated}/rsx_vulkan_encode.inc")
add_test(NAME r1_movie_pace_off COMMAND test_r1_movie_pace 0 "${generated}/rsx_vulkan_encode.inc")
set_tests_properties(r1_movie_pace_off PROPERTIES ENVIRONMENT RFOM_MOVIE_PACE=0)
add_executable(test_r1_movie_lfc test_r1_movie_lfc.c)
target_compile_definitions(test_r1_movie_lfc PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_movie_lfc COMMAND test_r1_movie_lfc 1 "${generated}/rsx_vulkan_encode.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../main.cpp")
add_test(NAME r1_movie_lfc_off COMMAND test_r1_movie_lfc 0 "${generated}/rsx_vulkan_encode.inc")
set_tests_properties(r1_movie_lfc_off PROPERTIES ENVIRONMENT RFOM_MOVIE_LFC_REPEATS=0)
add_executable(test_r1_gputime test_r1_gputime.c)
target_compile_definitions(test_r1_gputime PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_gputime COMMAND test_r1_gputime 1 "${generated}/rsx_vulkan_encode.inc")
set_tests_properties(r1_gputime PROPERTIES ENVIRONMENT RFOM_GPU_TIMING=1)
add_test(NAME r1_gputime_off COMMAND test_r1_gputime 0 "${generated}/rsx_vulkan_encode.inc")
add_executable(test_r1_profile test_r1_profile.cpp "${CMAKE_CURRENT_SOURCE_DIR}/../../rfom_profile.cpp")
target_compile_definitions(test_r1_profile PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_profile COMMAND test_r1_profile 1 "${CMAKE_CURRENT_BINARY_DIR}/profile-fixture")
set_tests_properties(r1_profile PROPERTIES ENVIRONMENT RFOM_PROFILE=1)
add_test(NAME r1_profile_off COMMAND test_r1_profile 0 "${CMAKE_CURRENT_BINARY_DIR}/profile-fixture-off")
add_executable(test_r1_native_draw test_r1_native_draw.cpp)
target_compile_definitions(test_r1_native_draw PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_native_draw COMMAND test_r1_native_draw 1)
set_tests_properties(r1_native_draw PROPERTIES ENVIRONMENT RFOM_NATIVE_SHADOW=1)
add_test(NAME r1_native_draw_off COMMAND test_r1_native_draw 0)
add_executable(test_r1_rsx_prof test_r1_rsx_prof.c)
target_compile_definitions(test_r1_rsx_prof PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_rsx_prof COMMAND test_r1_rsx_prof "${generated}/rsx_vulkan_encode.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../rfom_pcfeat.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/../../rfom_pcextra.cpp")
add_executable(test_r1_movie_vsync test_r1_movie_vsync.c)
target_compile_definitions(test_r1_movie_vsync PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_movie_vsync COMMAND test_r1_movie_vsync 1 "${generated}/rsx_vulkan_encode.inc")
add_test(NAME r1_movie_vsync_off COMMAND test_r1_movie_vsync 0 "${generated}/rsx_vulkan_encode.inc")
set_tests_properties(r1_movie_vsync_off PROPERTIES ENVIRONMENT RFOM_MOVIE_VSYNC=0)
# V7: OLD PS3_DISPLAY_GAMMA / F9 Brightness (pc_set_gamma): out = in^g in an SDR present pass after
# FXAA and the area pass (r1_pc_grade.h); RFOM_GAMMA_PASS=0 turns the pass off.
# V8: OLD colour-blind filter (g_pc_cvd_mode, F9 Colour-blind filter) in the same pass, one pipeline
# per mode; in HDR before the HDR pass (OLD: on the SDR source). RFOM_CVD_PASS=0 turns it off.
# V9: OLD RFOM_LUT / RFOM_LUT_MIX colour grading (remaster, off unless RFOM_LUT names a luts\*.cube),
# first in the same pass; the 16^3 table in a 256x16 RGBA32F texture at t1, uploaded on the first present.
# V6: OLD RSX_SHARPEN (0..2, engine default 0) as its own pass at the source size after FXAA, before the
# area / HDR pass and the grade pass; the amount baked into the shader. RFOM_SHARPEN_PASS=0 turns it off.
set(grade_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_pc_grade.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${grade_h}")
file(READ "${generated}/rsx_vulkan_encode.inc" vk_source)
r1_hook(vk_source "#include \"${mv_h}\"" "#include \"${grade_h}\"
static VkPipeline s_r1_grade_pso[2][4];   /* [LUT][colour-blind mode] */
static u32 s_r1_grade_obj, s_r1_cvd_obj, s_r1_lut_tex;
static int s_r1_lut_on;
static float s_r1_lut_tab[4096 * 4];
static VkPipeline s_r1_sharp_pso;
static u32 s_r1_sharp_obj;
#include \"${mv_h}\"")
set(grade_init "    /* RSX_HDR's present pass (kPresentHdrHLSL)")
set(r1_rep [=[    r1_gamma_init();
    s_r1_lut_on = r1_lut_load(s_r1_lut_tab);
    for (int r1_l = 0; r1_l < 2; r1_l++)
        for (int r1_m = 0; r1_m < 4; r1_m++) {
            char r1_t[sizeof kR1GradeHLSL + 48];
            const int r1_want = r1_l ? s_r1_lut_on && (!r1_m || r1_cvd_pass_on()) : (r1_m ? r1_cvd_pass_on() : r1_gamma_pass_on());
            if (r1_want && r1_grade_hlsl(r1_m, r1_l, r1_t, sizeof r1_t))
                s_r1_grade_pso[r1_l][r1_m] = eng_helper_pso(eng_module(r1_t, RSX_SPV_STAGE_FRAGMENT, "present r1 grade"), VK_FORMAT_R8G8B8A8_UNORM);
        }
    {   char r1_s[sizeof kR1SharpenHLSL + 48];
        if (r1_sharpen_hlsl(r1_sharpen_amount(), r1_s, sizeof r1_s))
            s_r1_sharp_pso = eng_helper_pso(eng_module(r1_s, RSX_SPV_STAGE_FRAGMENT, "present r1 sharpen"), VK_FORMAT_R8G8B8A8_UNORM);
    }
]=])
string(APPEND r1_rep "${grade_init}")
r1_hook(vk_source "${grade_init}" "${r1_rep}")
set(grade_hdr "                if (s_hdr_on && s_present_hdr_pso && vw <= 16384 && vh <= 16384) {")
set(r1_rep [=[                if (s_r1_sharp_pso) {   /* V6: RSX_SHARPEN at the source size, before everything else (OLD) */
                    const u32 r1_so = eng_present_target(&s_r1_sharp_obj, src->w, src->h);
                    if (r1_so) { eng_present_pass(s_r1_sharp_pso, shown, r1_so); shown = r1_so; }
                }
                /* V7/V8/V9: PS3_DISPLAY_GAMMA, the colour-blind filter and RFOM_LUT (r1_pc_grade.h) */
                float r1_g; int r1_cv;
                const int r1_lt = s_r1_lut_on && s_r1_lut_tex && eng_obj(s_r1_lut_tex) ? 1 : 0;
                const int r1_plan = r1_grade_plan(s_hdr_on && s_present_hdr_pso, r1_lt, &r1_g, &r1_cv);
                const VkPipeline r1_pso = s_r1_grade_pso[r1_lt][r1_cv];
                if (r1_plan == 1 && r1_pso) {   /* HDR: on the SDR source, no constants */
                    const u32 r1_co = eng_present_target(&s_r1_cvd_obj, src->w, src->h);
                    if (r1_co) { if (r1_lt) eng_helper_t1(s_r1_lut_tex); eng_present_pass(r1_pso, shown, r1_co); shown = r1_co; }
                }
]=])
string(APPEND r1_rep "${grade_hdr}")
r1_hook(vk_source "${grade_hdr}" "${r1_rep}")
set(grade_pass "                if (shown != present_surface) src = eng_obj(shown);")
set(r1_rep [=[                {   /* SDR: at the size shown, after FXAA and the area pass */
                    const EngObj* r1_gs = shown == present_surface ? src : eng_obj(shown);
                    if (r1_plan == 2 && r1_pso && r1_gs) {
                        const u32 r1_go = eng_present_target(&s_r1_grade_obj, r1_gs->w, r1_gs->h);
                        const float r1_k[8] = { r1_g, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
                        if (r1_go) {
                            eng_helper_constants(r1_k, 8);
                            if (r1_lt) eng_helper_t1(s_r1_lut_tex);
                            eng_present_pass(r1_pso, shown, r1_go); shown = r1_go;
                        }
                    }
                }
]=])
string(APPEND r1_rep "${grade_pass}")
r1_hook(vk_source "${grade_pass}" "${r1_rep}")
set(grade_free "        if (s_area_pso) vkDestroyPipeline(s_dev, s_area_pso, NULL);")
r1_hook(vk_source "${grade_free}" "${grade_free}
        for (int r1_m = 0; r1_m < 8; r1_m++) {
            if (s_r1_grade_pso[r1_m >> 2][r1_m & 3]) vkDestroyPipeline(s_dev, s_r1_grade_pso[r1_m >> 2][r1_m & 3], NULL);
            s_r1_grade_pso[r1_m >> 2][r1_m & 3] = VK_NULL_HANDLE;
        }
        if (s_r1_sharp_pso) vkDestroyPipeline(s_dev, s_r1_sharp_pso, NULL);
        s_r1_sharp_pso = VK_NULL_HANDLE;")
# V9: the LUT texture made and its upload recorded on the first present, before this submit records.
set(grade_lut "    if (!s_walker_tid) s_walker_tid = GetCurrentThreadId();")
set(r1_rep [=[
    if (s_r1_lut_on && !s_r1_lut_tex && present_surface && s_ready) {
        s_r1_lut_tex = eng_image(OBJ_TEXTURE, VK_FORMAT_R32G32B32A32_SFLOAT, 256, 16, 1, 1,
                                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        EngObj* r1_lo = eng_obj(s_r1_lut_tex);
        if (r1_lo) r1_lo->view = make_view(r1_lo->img, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, k_identity);
        if (r1_lo && r1_lo->view) {
            eng_upload_rows(s_r1_lut_tex, 0, 0, 256, 16, s_r1_lut_tab, 256 * 16, 16);
            if (!s_rec_count || s_rec[s_rec_count - 1].kind != ENG_REC_UPLOAD || s_rec[s_rec_count - 1].depth != s_r1_lut_tex) {
                eng_obj_release(NULL, s_r1_lut_tex); s_r1_lut_tex = 0;   /* not recorded: again next present */
            }
        } else { fprintf(stderr, "[display] colour LUT: no texture; off\n"); if (s_r1_lut_tex) eng_obj_release(NULL, s_r1_lut_tex); s_r1_lut_on = 0; s_r1_lut_tex = 0; }
    }]=])
r1_hook(vk_source "${grade_lut}" "${grade_lut}\n${r1_rep}")
set(grade_reset "    s_obj_count = s_obj_free_count = s_retired_count = 0;")
r1_hook(vk_source "${grade_reset}" "${grade_reset}\n    s_r1_grade_obj = s_r1_cvd_obj = s_r1_lut_tex = s_r1_sharp_obj = 0;   /* V6-V9: their objects are gone */")
# V10: OLD RFOM_HDR_SAT / PORT_HDR_SAT (0..2, default 1 = CE's picture exactly) in the HDR present pass,
# OLD's BT.2020-linear chroma scale after the paper white (r1_hdr_sat.h); the amount in hdr2.z.
set(hs_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_hdr_sat.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${hs_h}")
r1_hook(vk_source "#include \"${grade_h}\"" "#include \"${hs_h}\"\n#include \"${grade_h}\"")
r1_hook(vk_source "        size_t n = strlen(kPresentHdrHLSL);"
    "        const char* r1_hsrc = r1_hdr_sat_hlsl(kPresentHdrHLSL);   /* V10 */\n        size_t n = strlen(r1_hsrc);")
r1_hook(vk_source "memcpy(t, kPresentHdrHLSL, n + 1);" "memcpy(t, r1_hsrc, n + 1);")
r1_hook(vk_source "s_hdr_pq ? 1.0f : 0.0f, s_hdr_hue, 0.0f, 0.0f };" "s_hdr_pq ? 1.0f : 0.0f, s_hdr_hue, r1_hdr_sat(), 0.0f };")
# D7a: OLD's F12 / PrtScn screenshot (r1_shot.h): the frame copied in the present (before the HDR pass
# with RSX_HDR), written by a thread after the submit; the keys are in r1_ce_window.c (RSX_SCREENSHOT=0 off).
set(shot_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_shot.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shot_h}")
r1_hook(vk_source "#include \"${grade_h}\"" "#define R1_SHOT_ENGINE\n#include \"${shot_h}\"\n#include \"${grade_h}\"")
set(shot_ho "                    const u32 ho = eng_present_target_fmt(&s_hdr_obj, vw, vh, s_swap_fmt);")
r1_hook(vk_source "${shot_ho}" "                    r1_shot_grab(shown == present_surface ? src : eng_obj(shown));   /* D7a: the SDR frame */\n${shot_ho}")
set(shot_blit "                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);")
r1_hook(vk_source "${shot_blit}" "${shot_blit}\n                r1_shot_grab(src);   /* D7a */")
set(shot_wait "    if (wait || (present_surface && s_headless)) fence_wait(f);")
r1_hook(vk_source "${shot_wait}" "${shot_wait}\n    r1_shot_after(f);   /* D7a */")
# C8: OLD RFOM_DISPLAY_SYNC fixed-refresh pacing (r1_display_sync.h + project/port_display_sync.h): auto
# measures VRR, presents FIFO until it decides, on a fixed refresh paces the limiter to refresh / k (FIFO,
# phase-locked); the chain is rebuilt only when the present mode changes. RFOM_DISPLAY_SYNC=off turns it off.
set(pds_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_display_sync.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pds_h}" "${CMAKE_CURRENT_SOURCE_DIR}/../../port_display_sync.h")
r1_hook(vk_source "#include \"${grade_h}\"" "#include \"${pds_h}\"\nstatic int s_r1_pds_fifo;   /* C8 */\n#include \"${grade_h}\"")
set(pds_mw "        if (r1_mw != s_r1_movie_fifo) {")
r1_hook(vk_source "${pds_mw}" "        const int r1_pf = r1_pds_present(s_vsync, !s_vsync && r1_movie_on_screen(), s_hwnd);   /* C8 */
        const int r1_old = s_r1_movie_fifo || s_r1_pds_fifo;
        s_r1_pds_fifo = r1_pf;
        if ((r1_mw || r1_pf) == r1_old) s_r1_movie_fifo = r1_mw;   /* the same present mode: no rebuild */
        if ((r1_mw || r1_pf) != r1_old) {")
r1_hook(vk_source "    if (!s_vsync && !s_r1_movie_fifo) {" "    if (!s_vsync && !s_r1_movie_fifo && !s_r1_pds_fifo) {")
set(pds_pr "        const VkResult pr = vkQueuePresentKHR(s_queue, &pi);")
r1_hook(vk_source "${pds_pr}" "${pds_pr}\n        r1_pds_after_present();   /* C8 */")
# D2: OLD's frame-time readout (rsx_d3d12_backend.c ft_note_present + the title block): FPS / frame ms in the
# title (RSX_TITLE_STATS=0 off), "[present] 5 s" with PORT_STATS_LOG=1, logs/frametimes.csv with RSX_FRAMETIME_CSV=1.
set(ft_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_frametime.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ft_h}")
r1_hook(vk_source "#include \"${pds_h}\"" "#include \"${ft_h}\"\n#include \"${pds_h}\"")
r1_hook(vk_source "        r1_pds_after_present();   /* C8 */" "        r1_pds_after_present();   /* C8 */\n        r1_ft_present(s_hwnd);   /* D2 */")
# D10: CE counts records dropped past ENG_MAX_RECORDS (or with no target) in s_dropped and never says so;
# report them per submit (rate-limited) and in total at exit. RSX_REC_DROPS=0 = silent (r1_rec_drops.h).
set(rd_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_rec_drops.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rd_h}")
r1_hook(vk_source "#include \"${ft_h}\"" "#define R1_RD_ENGINE\n#include \"${rd_h}\"\n#include \"${ft_h}\"")
set(rd_sub "    if (!s_walker_tid) s_walker_tid = GetCurrentThreadId();")
r1_hook(vk_source "${rd_sub}" "    r1_rd_submit(s_dropped, s_rec_count);   /* D10 */\n${rd_sub}")
# V11: OLD's RFOM_SHADOW_SCALE (aux_scale): non-16:9 targets (the light-space maps) at their own scale, default
# min(OLD RSX_RES_SCALE, 2) via play.py's RSX_SHADOW_SCALE; R1_CE_SHADOW_SCALE=0 = one scale (r1_shadow_scale.h).
option(R1_CE_SHADOW_SCALE "Vulkan light-space targets take OLD's RFOM_SHADOW_SCALE" ON)
if(R1_CE_SHADOW_SCALE)
    set(ss_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_shadow_scale.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ss_h}")
    file(READ "${generated}/rsx_vulkan_engine.c" vk_engine)
    set(ss_scales "static int eng_scales(u32 w, u32 h) { return s_scale != 1.0f && w >= s_scale_min && h >= s_scale_min; }")
    r1_hook(vk_engine "${ss_scales}" "${ss_scales}\n#include \"${ss_h}\"")
    r1_hook(vk_engine "static void eng_read_scale(void)\n{" "static void eng_read_scale_ce(void)\n{")
    set(ss_types "/* ---- types ---")
    r1_hook(vk_engine "${ss_types}"
        "static void eng_read_scale(void) { eng_read_scale_ce(); r1_ss_read(s_scale); }   /* V11 */\n\n${ss_types}")
    r1_hook(vk_engine "#define ENG_Q_SCALED 0x80000000u"
        "#define ENG_Q_SCALED 0x80000000u\n#define ENG_Q_AUX 0x40000000u     /* V11: counted at the aux scale */")
    r1_hook(vk_engine "    if ((qv & ENG_Q_SCALED) && s_scale != 1.0f) c = (u64)((double)c / ((double)s_scale * (double)s_scale) + 0.5);"
        "    if ((qv & ENG_Q_SCALED) && s_scale != 1.0f) {
        const double r1q = (qv & ENG_Q_AUX) ? (double)s_r1_aux : (double)s_scale;   /* V11 */
        c = (u64)((double)c / (r1q * r1q) + 0.5);
    }")
    set(ss_owner "static int eng_obj_scaled(u32 handle)\n{\n    const EngObj* o = eng_owner(handle);\n    return o && o->gw && o->gh && (o->w != o->gw || o->h != o->gh);\n}")
    r1_hook(vk_engine "${ss_owner}" "${ss_owner}
/* V11: the scale a new target of this guest size is made at (1 = the guest size), and an object's own. */
static float r1_target_fx(u32 w, u32 h)
{
    if (!eng_scales(w, h)) return 1.0f;
    return r1_ss_fx(w, h, s_scale, s_r1_aux, s_r1_aux_killed, s_width, s_height);
}
static float eng_obj_fx(u32 handle)
{
    const EngObj* o = eng_owner(handle);
    if (!o || !o->gw || !o->gh || (o->w == o->gw && o->h == o->gh)) return 1.0f;
    if (s_r1_aux != s_scale && o->w == r1_sc_dimf(o->gw, s_r1_aux) && o->h == r1_sc_dimf(o->gh, s_r1_aux)) return s_r1_aux;
    return s_scale;
}")
    r1_hook(vk_engine "    const int scaled = eng_scales(w, h);\n    const u32 sw = scaled ? sc_dim(w) : w, sh = scaled ? sc_dim(h) : h;"
        "    const float r1fx = r1_target_fx(w, h);   /* V11 */\n    const u32 sw = r1_sc_dimf(w, r1fx), sh = r1_sc_dimf(h, r1fx);")
    r1_hook(vk_engine "    if (!eng_scales(w, h)) return eng_depth_target_create_host(w, h, w, h);\n    return eng_depth_target_create_host(sc_dim(w), sc_dim(h), w, h);"
        "    const float r1fx = r1_target_fx(w, h);   /* V11 */\n    return eng_depth_target_create_host(r1_sc_dimf(w, r1fx), r1_sc_dimf(h, r1fx), w, h);")
    r1_hook(vk_engine "    const int scaled = eng_obj_scaled(surface);
    const u32 w = gw == t->gw ? t->w : (scaled ? sc_dim(gw) : gw);
    const u32 h = gh == t->gh ? t->h : (scaled ? sc_dim(gh) : gh);"
        "    const float r1fx = eng_obj_fx(surface);   /* V11 */
    const u32 w = gw == t->gw ? t->w : r1_sc_dimf(gw, r1fx);
    const u32 h = gh == t->gh ? t->h : r1_sc_dimf(gh, r1fx);")
    r1_hook(vk_engine "    if (eng_obj_scaled(depth)) { w = sc_dim(w); h = sc_dim(h); }"
        "    { const float r1fx = eng_obj_fx(depth); w = r1_sc_dimf(w, r1fx); h = r1_sc_dimf(h, r1fx); }   /* V11 */")
    r1_hook(vk_engine "    if (eng_obj_scaled(depth)) sc_rect(&x, &y, &w, &h);"
        "    { const float r1fx = eng_obj_fx(depth); if (r1fx != 1.0f) r1_sc_rectf(&x, &y, &w, &h, r1fx); }   /* V11 */")
    file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_engine.c" CONTENT "@vk_engine@" @ONLY)
    r1_hook(vk_source "    const float f = scaled ? s_scale : 1.0f;" "    const float f = scaled ? s_r1_pass_fx : 1.0f;   /* V11 */")
    r1_hook(vk_source "    if (sw && sh && scaled) sc_rect(&sx, &sy, &sw, &sh);" "    if (sw && sh && scaled) r1_sc_rectf(&sx, &sy, &sw, &sh, f);")
    set(ss_pass "    const int scaled = eng_obj_scaled(nrt ? r->rt[0] : depth);")
    r1_hook(vk_source "${ss_pass}" "${ss_pass}
    const float r1fx = eng_obj_fx(nrt ? r->rt[0] : depth); s_r1_pass_fx = r1fx;   /* V11 */
    if (r1_ss_check(s_scale, r1fx, r->pipeline && r->pipeline <= s_pipe_count && s_pipe[r->pipeline - 1].ps_plain,
                    nrt && real_depth ? eng_obj_fx(depth) : r1fx)) g_rsx_display_reload = 1;")
    r1_hook(vk_source "(scaled ? ENG_Q_SCALED : 0u)"
        "(scaled ? ENG_Q_SCALED | (r1fx == s_r1_aux && s_r1_aux != s_scale ? ENG_Q_AUX : 0u) : 0u)")
    r1_hook(vk_source "        const int now = eng_scales(o->gw, o->gh);"
        "        const float r1fx = r1_target_fx(o->gw, o->gh);   /* V11 */\n        const int now = r1fx != 1.0f;")
    r1_hook(vk_source "        const u32 nw = now ? sc_dim(o->gw) : o->gw, nh = now ? sc_dim(o->gh) : o->gh;"
        "        const u32 nw = r1_sc_dimf(o->gw, r1fx), nh = r1_sc_dimf(o->gh, r1fx);")
    r1_hook(vk_source "    if (s_scale != os) eng_rescale();" "    if (s_scale != os || r1_ss_take_rescale()) eng_rescale();   /* V11 */")
endif()
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_encode.inc" CONTENT "@vk_source@" @ONLY)
add_executable(test_r1_rec_drops test_r1_rec_drops.c)
target_compile_definitions(test_r1_rec_drops PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_rec_drops COMMAND test_r1_rec_drops "${generated}/rsx_vulkan_encode.inc")
add_test(NAME r1_rec_drops_off COMMAND test_r1_rec_drops "${generated}/rsx_vulkan_encode.inc" off)
set_tests_properties(r1_rec_drops_off PROPERTIES ENVIRONMENT RSX_REC_DROPS=0)
add_executable(test_r1_shadow_scale test_r1_shadow_scale.c)
target_compile_definitions(test_r1_shadow_scale PRIVATE _CRT_SECURE_NO_WARNINGS)
if(R1_CE_SHADOW_SCALE)
    add_test(NAME r1_shadow_scale COMMAND test_r1_shadow_scale
        "${generated}/rsx_vulkan_engine.c" "${generated}/rsx_vulkan_encode.inc")
endif()
add_test(NAME r1_shadow_scale_off COMMAND test_r1_shadow_scale - - off)
set_tests_properties(r1_shadow_scale_off PROPERTIES ENVIRONMENT R1_CE_SHADOW_SCALE=0)
add_executable(test_r1_shot test_r1_shot.c)
target_include_directories(test_r1_shot PRIVATE "${vk}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(test_r1_shot PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_shot COMMAND test_r1_shot "${generated}/rsx_vulkan_encode.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../rfom_pcextra.cpp")
add_executable(test_r1_display_sync test_r1_display_sync.c)
target_compile_definitions(test_r1_display_sync PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_display_sync COMMAND test_r1_display_sync "${generated}/rsx_vulkan_encode.inc")
add_executable(test_r1_frametime test_r1_frametime.c)
target_compile_definitions(test_r1_frametime PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_frametime COMMAND test_r1_frametime "${generated}/rsx_vulkan_encode.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../ps3recomp/libs/video/rsx_d3d12_backend.c")
add_executable(test_r1_pc_grade test_r1_pc_grade.c)
target_compile_definitions(test_r1_pc_grade PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_pc_grade COMMAND test_r1_pc_grade 1 "${generated}/rsx_vulkan_encode.inc")
add_test(NAME r1_pc_grade_off COMMAND test_r1_pc_grade 0 "${generated}/rsx_vulkan_encode.inc")
set_tests_properties(r1_pc_grade_off PROPERTIES ENVIRONMENT "RFOM_GAMMA_PASS=0;RFOM_CVD_PASS=0;RFOM_SHARPEN_PASS=0")
# V17: OLD RSX_TEX_MIPS (default 1): CE uploads the guest mip chain on every texture; RSX_TEX_MIPS=0
# uploads and hashes level 0 only on 2D textures, as OLD (r1_tex_mips.h).
set(tm_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_tex_mips.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tm_h}")
file(READ "${generated}/rsx_draw_engine.c" engine)
set(tm_slot "static u32 eng_texture_slot(u32 location, u32 offset, u32 fmt, u32 w, u32 h,")
r1_hook(engine "${tm_slot}" "#include \"${tm_h}\"\n${tm_slot}")
set(tm_span "    const u32 gfmt = fmt & ~ENG_TEX_SIGNED;   /* fmt itself is the key and the upload's */")
r1_hook(engine "${tm_span}" "    levels = r1_tex_levels(levels, cube, depth);   /* V17: RSX_TEX_MIPS=0 = level 0 only (2D) */\n${tm_span}")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
add_executable(test_r1_tex_mips test_r1_tex_mips.c "${video}/rsx_texture_layout.c")
target_include_directories(test_r1_tex_mips PRIVATE "${video}" "${R1_CE_ROOT}/include")
target_compile_definitions(test_r1_tex_mips PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_tex_mips COMMAND test_r1_tex_mips 1 "${generated}/rsx_draw_engine.c")
add_test(NAME r1_tex_mips_off COMMAND test_r1_tex_mips 0 "${generated}/rsx_draw_engine.c")
set_tests_properties(r1_tex_mips_off PROPERTIES ENVIRONMENT RSX_TEX_MIPS=0)
# C11: OLD RSX_TEX_WRITEWATCH (default 1): the texture cache's change stamp from the guest VM's
# MEM_WRITE_WATCH (OLD tw_poll) instead of hashing every cached texture every frame; 0 = hash only.
set(tw_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_texwatch.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${tw_h}")
file(READ "${generated}/rsx_draw_engine.c" engine)
r1_hook(engine "int g_eng_tex_watch = -1;" "#include \"${tw_h}\"\nint g_eng_tex_watch = -1;")
r1_hook(engine "(s_guest_watch ? 1 : 0) : (vm_watch_available() ? 1 : 0);"
    "(s_guest_watch ? 1 : 0) : (r1_tw_available() ? 1 : 0);   /* C11 */")
r1_hook(engine "    *stamp = vm_watch_arm(ea, span, &unwatched);"
    "    *stamp = r1_tw_arm(ea, span, &unwatched);   /* C11: GetWriteWatch generations */")
r1_hook(engine "    return g_rsx_tex_pages && !s_guest_reader;"
    "    return g_rsx_tex_pages && !s_guest_reader && !r1_tw_mode();   /* C11: no open pages */")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
add_executable(test_r1_texwatch test_r1_texwatch.c r1_texwatch.c)
target_include_directories(test_r1_texwatch PRIVATE "${R1_CE_ROOT}/include")
target_compile_definitions(test_r1_texwatch PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_texwatch COMMAND test_r1_texwatch 1 "${generated}/rsx_draw_engine.c")
add_test(NAME r1_texwatch_off COMMAND test_r1_texwatch 0 "${generated}/rsx_draw_engine.c")
set_tests_properties(r1_texwatch_off PROPERTIES ENVIRONMENT RSX_TEX_WRITEWATCH=0)
# P1: OLD's shader precompile before play (PORT_SHADER_PRELOAD / RSX_PSO_PRECOMPILE, default on): the pipeline
# list's workers at normal priority on OLD's thread count while the render thread waits, pumping the window
# (skip keys, budget, progress title); 0 = CE's background warm-up only. The generated copy of the list sits
# beside the generated encode.inc, whose #include finds it first.
set(pp_h "${CMAKE_CURRENT_SOURCE_DIR}/r1_pso_preload.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${pp_h}" "${video}/rsx_vulkan_pipeline_list.inc")
file(READ "${video}/rsx_vulkan_pipeline_list.inc" plist)
r1_hook(plist "static HANDLE s_warm_threads[8];" "#include \"${pp_h}\"
static HANDLE s_warm_threads[R1_PSO_MAX_THREADS];   /* P1: OLD's up to 64 */
static volatile LONG s_r1_pso_boot;   /* P1: play waits for the workers */
static int r1_pso_boot_wanted(void) { return !s_headless && s_hwnd && r1_pso_preload_on(); }")
r1_hook(plist "    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);"
    "    r1_pso_worker_priority(&s_r1_pso_boot);   /* P1: normal while play waits */")
r1_hook(plist "!(wait && wait[0] == '1')))" "!(wait && wait[0] == '1') && !r1_pso_boot_wanted()))")
r1_hook(plist "    if (!s_list_npp || (pw && pw[0] == '0')) return;"
    "    s_r1_pso_boot = s_list_npp && r1_pso_boot_wanted();   /* P1 */
    if (!s_list_npp || (pw && pw[0] == '0' && !s_r1_pso_boot)) return;")
r1_hook(plist "    if (n > 8) n = 8;"
    "    if (n > 8) n = 8;
    if (s_r1_pso_boot) n = r1_pso_threads(si.dwNumberOfProcessors, s_list_npp);   /* P1: OLD's count */")
r1_hook(plist "    if (!wait || wait[0] != '1') return;"
    "    if (s_r1_pso_boot) {   /* P1: OLD's wait, the window kept alive */
        const char* r1_pw = getenv(\"PS3RECOMP_PSO_PREWARM\");
        r1_pso_wait(s_warm_threads, s_warm_nthreads, s_hwnd, &s_warm_done, s_list_npp, &s_r1_pso_boot, &s_warm_quit,
                    &s_window_closed, !(r1_pw && r1_pw[0] == '0'));
        return;
    }
    if (!wait || wait[0] != '1') return;")
file(CONFIGURE OUTPUT "${generated}/rsx_vulkan_pipeline_list.inc" CONTENT "@plist@" @ONLY)
add_executable(test_r1_pso_preload test_r1_pso_preload.c)
target_compile_definitions(test_r1_pso_preload PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(test_r1_pso_preload PRIVATE user32)
add_test(NAME r1_pso_preload COMMAND test_r1_pso_preload "${generated}/rsx_vulkan_pipeline_list.inc"
    "${generated}/rsx_vulkan_encode.inc" "${CMAKE_CURRENT_SOURCE_DIR}/../../../ps3recomp/libs/video/rsx_d3d12_backend.c")
# V12 test: exact OLD parse (port_dlss_quality.h verbatim), key/clamp, hook pins; default and RSX_LOD_BIAS=-0.5
add_executable(test_r1_lod_bias test_r1_lod_bias.c)
target_include_directories(test_r1_lod_bias PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../ps3recomp/libs/video")
add_test(NAME r1_lod_bias COMMAND test_r1_lod_bias 0 "${generated}/rsx_vulkan_engine.c")
add_test(NAME r1_lod_bias_set COMMAND test_r1_lod_bias -0.5 "${generated}/rsx_vulkan_engine.c")
set_tests_properties(r1_lod_bias_set PROPERTIES ENVIRONMENT RSX_LOD_BIAS=-0.5)
# V10 test: OLD parse, BT.2020 math vs OLD, OLD literals (OLD source), shader placement, hook pins
add_executable(test_r1_hdr_sat test_r1_hdr_sat.c)
target_include_directories(test_r1_hdr_sat PRIVATE "${video}")
target_compile_definitions(test_r1_hdr_sat PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME r1_hdr_sat COMMAND test_r1_hdr_sat "${CMAKE_CURRENT_SOURCE_DIR}/../../../ps3recomp/libs/video/rsx_d3d12_backend.c" "${generated}/rsx_vulkan_encode.inc")
# V23 test: RSX_START_BACKGROUND first-character rule (hook from handoff_fixture/video.cmake)
if(R1_CE_HANDOVER AND (R1_CE_D24_ROUND OR R1_CE_PASS_TRACE))
    add_executable(test_r1_start_bg test_r1_start_bg.c)
    add_test(NAME r1_start_bg COMMAND test_r1_start_bg "${generated}/rsx_vulkan_engine.c")
endif()
file(CONFIGURE OUTPUT "${generated}/cellGcmSys.c" CONTENT "@patched@" @ONLY NEWLINE_STYLE LF)
# V1: OLD's FSR 3.1 native AA on the Vulkan engine (r1_fsr_vk.h): the bridge shares rsx_dlss.cpp's record-side state.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${video}/rsx_dlss.cpp")
file(READ "${video}/rsx_dlss.cpp" dlss_source)
string(APPEND dlss_source "\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/r1_fsr_vk.inc\"\n")
file(CONFIGURE OUTPUT "${generated}/rsx_dlss.cpp" CONTENT "@dlss_source@" @ONLY)
add_executable(test_r1_fsr_vk test_r1_fsr_vk.cpp "${generated}/rsx_dlss.cpp")
set(ffx_vk_inc "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ffx_vk/include")
target_include_directories(test_r1_fsr_vk PRIVATE "${video}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(test_r1_fsr_vk SYSTEM PRIVATE "${vk}" "${glsl}" "${CMAKE_CURRENT_BINARY_DIR}/compat" "${ffx_vk_inc}")
target_compile_definitions(test_r1_fsr_vk PRIVATE _CRT_SECURE_NO_WARNINGS "R1_GEN_ENCODE=\"${generated}/rsx_vulkan_encode.inc\"" "R1_GEN_ENGINE=\"${generated}/rsx_vulkan_engine.c\"" "R1_D3D12_ENGINE=\"${video}/rsx_d3d12_engine.c\"" "R1_FSR_GPU=\"${CMAKE_CURRENT_SOURCE_DIR}/r1_fsr_vk_gpu.inc\"")
target_link_libraries(test_r1_fsr_vk PRIVATE d3dcompiler d3d12 chimera_host_glslang)
target_compile_features(test_r1_fsr_vk PRIVATE cxx_std_20)
add_test(NAME r1_fsr_vk COMMAND test_r1_fsr_vk)
set_tests_properties(r1_fsr_vk PROPERTIES ENVIRONMENT "FSR=1;UPSCALER=;DLSS=;FSR_MODE=;DLSS_JITTER=;DLSS_JSIGN=;FSR_SHARPNESS=0.25")
add_test(NAME r1_fsr_vk_dlaa COMMAND test_r1_fsr_vk dlaa)
set_tests_properties(r1_fsr_vk_dlaa PROPERTIES ENVIRONMENT "UPSCALER=dlaa;FSR=;DLSS=")
add_test(NAME r1_fsr_vk_off COMMAND test_r1_fsr_vk off)
set_tests_properties(r1_fsr_vk_off PROPERTIES ENVIRONMENT "UPSCALER=;FSR=0;DLSS=;DLSS_PROBE=")
add_test(NAME r1_fsr_vk_upscale COMMAND test_r1_fsr_vk upscale)
set_tests_properties(r1_fsr_vk_upscale PROPERTIES ENVIRONMENT "FSR=1;FSR_MODE=performance;UPSCALER=;DLSS=;DLSS_JITTER=;DLSS_JSIGN=;DLSS_PROBE=;DLSS_MIPBIAS=")
add_test(NAME r1_fsr_vk_mblur COMMAND test_r1_fsr_vk)
set_tests_properties(r1_fsr_vk_mblur PROPERTIES ENVIRONMENT "FSR=1;UPSCALER=;DLSS=;FSR_MODE=;DLSS_JITTER=;DLSS_JSIGN=;FSR_SHARPNESS=0.25;PORT_MBLUR=250;RFOM_FSR_ALPHA=0")
add_library(r1_native_ce_video OBJECT EXCLUDE_FROM_ALL ${sources}
    "${generated}/cellGcmSys.c" "${generated}/rsx_draw_engine.c"
    "${video}/rsx_shader_msl.cpp" "${video}/rsx_shader_spirv.cpp" "${generated}/rsx_dlss.cpp"
    "${R1_CE_ROOT}/runtime/platform/env_cache.c" "${R1_CE_ROOT}/runtime/platform/vm_watch.c"
    r1_texwatch.c)
target_compile_features(r1_native_ce_video PRIVATE c_std_17 cxx_std_20)
# CE has a writer thread in ps3_ft_state; the title has a trigger-only recorder.
# Do not let selectany merge these incompatible layouts into the title PPU state.
target_compile_definitions(r1_native_ce_video PRIVATE _CRT_SECURE_NO_WARNINGS CHIMERA_CE_TITLE="r1"
    g_ps3_ft=r1_ce_ps3_ft PS3RECOMP_HAVE_VULKAN=1 PS3RECOMP_HAVE_GLSLANG_SPIRV=1)
target_include_directories(r1_native_ce_video SYSTEM PRIVATE "${vk}" "${glsl}" "${CMAKE_CURRENT_BINARY_DIR}/compat" "${ffx_vk_inc}")
target_link_libraries(r1_native_ce_video PUBLIC chimera_host_glslang)
target_include_directories(r1_native_ce_video PRIVATE "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/spu")
foreach(lib IN ITEMS video system filesystem input audio network spurs sync codec font misc)
    target_include_directories(r1_native_ce_video PRIVATE "${R1_CE_ROOT}/libs/${lib}")
endforeach()
native_ce_clock(r1_native_ce_video "${R1_CE_ROOT}")
# R1 tracks reservations in spu_coherency.c, not the CE header's private bitmap.
target_compile_definitions(r1_native_ce_video PRIVATE
    SPU_COH_BITMAP_H spu_coh_line_reserved=spu_coh_is_reserved)
option(R1_CE_SPU "Recompile all level SPU images against the CE context" OFF)
if(R1_CE_SPU)
    if(NOT R1_NATIVE_CE_GAME OR NOT R1_CE_PHASE_A)
        message(FATAL_ERROR "CE SPU requires the isolated Phase A level host")
    endif()
else()
    native_ce_rounds(ps3recomp "${sdk}/..")
endif()

add_library(r1_native_callback OBJECT EXCLUDE_FROM_ALL ../../r1_native_ce_callback.c)
target_include_directories(r1_native_callback PRIVATE "${sdk}/include" "${sdk}/runtime/ppu")
add_executable(r1_native_ce_link EXCLUDE_FROM_ALL ../test_r1_ce_native_get.c
    "${sdk}/runtime/host/host_stubs.c" title_vm.c)
target_compile_definitions(r1_native_ce_link PRIVATE R1_NATIVE_CE_HOST=1)
target_include_directories(r1_native_ce_link PRIVATE "${R1_CE_ROOT}/libs/video"
    "${sdk}/runtime/memory" "${sdk}/runtime/ppu" "${sdk}/runtime/spu")
target_link_libraries(r1_native_ce_link PRIVATE r1_native_callback r1_native_ce_video ps3recomp_runtime
    dbghelp user32 gdi32 winmm mfplat mfreadwrite mfuuid d3dcompiler d3d12 dxgi)
target_link_options(r1_native_ce_link PRIVATE "/MAP:${CMAKE_CURRENT_BINARY_DIR}/native.map")
enable_testing()
add_test(NAME r1_native_ce_run COMMAND r1_native_ce_link)
add_test(NAME r1_native_ce_word COMMAND r1_native_ce_link)
set_tests_properties(r1_native_ce_word PROPERTIES ENVIRONMENT "GCM_SUBCH7=1")

if(R1_NATIVE_CE_GAME)
    option(R1_CE_PHASE_A "Use staged CE runtime replacements in the isolated game build" OFF)
    if(R1_CE_PHASE_A)
        if(NOT R1_CE_USER_PLAY OR R1_CE_FRONTEND)
            message(FATAL_ERROR "Phase A requires the private level host")
        endif()
        include(ce_filesystem.cmake)
        include(ce_audio.cmake)
        r1_ce_filesystem()
        r1_ce_audio()
        get_target_property(units ps3recomp_runtime SOURCES)
        include(ce_clock.cmake)
        include(ce_av.cmake)
        include(ce_adec.cmake)
        include(ce_vdec.cmake)
        r1_ce_adec(adec)
        r1_ce_vdec(vdec)
        include(ce_netctl.cmake)
        include(ce_trophy.cmake)
        include(ce_memory.cmake)
        r1_ce_memory(memory_unit)
        r1_ce_trophy(trophy_units)
        r1_ce_netctl(netctl)
        r1_ce_clock(clock_units)
        r1_ce_av(av_units)
        list(REMOVE_ITEM units "${sdk}/libs/network/cellNetCtl.c"
            "${sdk}/runtime/syscalls/sys_memory.c"
            "${sdk}/libs/codec/cellAdec.c" "${sdk}/libs/codec/cellVdec.c"
            "${sdk}/libs/network/sceNpTrophy.c"
            "${sdk}/libs/network/cellHttp.c"
            "${sdk}/libs/system/cellRtc.c" "${sdk}/runtime/milestone.c"
            "${sdk}/libs/misc/cellAvconfExt.c" "${sdk}/libs/codec/vdec_ffmpeg.c")
        set_property(SOURCE ${av_units} "${adec}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
            INCLUDE_DIRECTORIES "${sdk}/include" "${sdk}/libs/misc" "${sdk}/libs/codec")
        # Reviewed non-identical replacements. Export and user callbacks require CE sysutil.
        set(ce_services
            libs/audio/cellVoice.c
            libs/codec/cellGifDec.c libs/codec/cellJpgDec.c libs/codec/cellPamf.c libs/codec/cellSail.c
            libs/filesystem/cellFsUtility.c libs/font/cellFont.c libs/hardware/cellGem.c
            libs/misc/cellOvis.c
            libs/misc/cellMusicExport.c libs/misc/cellOskDialog.c libs/misc/cellPhotoExport.c
            libs/misc/cellPhotoImport.c libs/misc/cellSheap.c libs/misc/cellVideoExport.c
            libs/network/cellSsl.c libs/network/cellSysutilAvc2.c libs/network/sceNpBasic.c
            libs/network/sceNpMatching2.c libs/network/sceNpSignaling.c
            libs/network/psnr/psnr.c libs/system/cellSysutilNpEula.c
            libs/system/cellSysmodule.c libs/system/cellUserInfo.c
            libs/system/cellGame.c libs/system/cellMsgDialog.c
            libs/sync/cellSync.c libs/sync/cellSync2.c runtime/prx/prx_loader.c
            runtime/syscalls/sys_rwlock.c)
        set(migrated ${clock_units} ${av_units} ${trophy_units} "${netctl}" "${adec}" "${vdec}" "${memory_unit}"
            "${CMAKE_CURRENT_SOURCE_DIR}/ce_ovis_bridge.c")
        option(R1_CE_PPU_SYNC "Use CE PPU workers, timers and synchronization together" OFF)
        if(R1_CE_PPU_SYNC)
            if(NOT R1_CE_SPU)
                message(FATAL_ERROR "CE PPU timers require CE event queues and LV2 registration")
            endif()
            foreach(root IN ITEMS sdk R1_CE_ROOT)
                add_library(check_ppu_${root} OBJECT check_ppu_abi.c)
                target_include_directories(check_ppu_${root} PRIVATE "${${root}}/runtime/syscalls"
                    "${${root}}/runtime/ppu" "${${root}}/include")
                add_dependencies(ps3recomp_runtime check_ppu_${root})
            endforeach()
            include(ce_threads.cmake)
            include(ce_timer.cmake)
            r1_ce_threads(workers)
            r1_ce_timer(timer)
            list(REMOVE_ITEM units "${sdk}/runtime/syscalls/sys_ppu_thread.c"
                "${sdk}/runtime/syscalls/sys_timer.c")
            list(APPEND migrated ${workers} "${timer}")
            list(APPEND ce_services runtime/syscalls/sys_cond.c runtime/syscalls/sys_mutex.c
                runtime/syscalls/sys_semaphore.c)
        endif()
        set(R1_CE_PORT_ROOT "" CACHE PATH "Reviewed CE checkout providing ce/port/online")
        if(R1_CE_PORT_ROOT)
            include(ce_online.cmake)
        endif()
        option(R1_CE_HOST_RUNTIME "Use CE guest filesystem and PRX host services" OFF)
        if(R1_CE_HOST_RUNTIME)
            if(NOT R1_CE_PORT_ROOT OR NOT R1_CE_PPU_SYNC)
                message(FATAL_ERROR "CE host services require CE online and PPU sync")
            endif()
            include(ce_host.cmake)
        endif()
        set(http "${CMAKE_CURRENT_BINARY_DIR}/ce_netctl/cellHttp.c")
        file(CONFIGURE OUTPUT "${http}" CONTENT
            "#include \"@R1_CE_ROOT@/libs/network/cellHttp.c\"\n#include \"@CMAKE_CURRENT_SOURCE_DIR@/ce_http_aliases.inc\"\n" @ONLY)
        set_property(SOURCE "${http}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
            INCLUDE_DIRECTORIES "${R1_CE_ROOT}/include")
        set_property(SOURCE "${http}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
            COMPILE_DEFINITIONS SPU_COH_BITMAP_H spu_coh_line_reserved=spu_coh_is_reserved)
        list(APPEND migrated "${http}" "${R1_CE_ROOT}/libs/codec/sail_movie_mf.cpp")
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/ce_ovis_bridge.c" TARGET_DIRECTORY ps3recomp_runtime
            PROPERTY INCLUDE_DIRECTORIES "${sdk}/runtime/ppu")
        foreach(unit IN LISTS units)
            file(RELATIVE_PATH rel "${sdk}" "${unit}")
            if(R1_CE_SPU AND rel MATCHES "^(libs/spurs/|runtime/spu/|runtime/syscalls/(spu_|lv2_register\\.c))")
                set(unit "${R1_CE_ROOT}/${rel}")
            elseif(rel MATCHES "^(libs|runtime|third_party)/" AND NOT rel MATCHES "^runtime/(spu/|syscalls/spu_)"
               AND EXISTS "${R1_CE_ROOT}/${rel}")
                file(SHA256 "${unit}" original)
                file(SHA256 "${R1_CE_ROOT}/${rel}" candidate)
                if(original STREQUAL candidate OR rel IN_LIST ce_services)
                    list(REMOVE_ITEM ce_services "${rel}")
                    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${unit}" "${R1_CE_ROOT}/${rel}")
                    set(unit "${R1_CE_ROOT}/${rel}")
                    set_property(SOURCE "${unit}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
                        INCLUDE_DIRECTORIES "${R1_CE_ROOT}/include")
                    set_property(SOURCE "${unit}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
                        COMPILE_DEFINITIONS SPU_COH_BITMAP_H spu_coh_line_reserved=spu_coh_is_reserved)
                endif()
            endif()
            list(APPEND migrated "${unit}")
        endforeach()
        if(ce_services)
            message(FATAL_ERROR "Missing Phase A service replacements: ${ce_services}")
        endif()
        if(R1_CE_SPU)
            include(ce_spu.cmake)
            r1_ce_channels(channels)
            list(REMOVE_ITEM migrated "${R1_CE_ROOT}/runtime/spu/spu_channels.c"
                "${R1_CE_ROOT}/runtime/spu/spu_raw.c" "${R1_CE_ROOT}/libs/spurs/cellSpurs.c"
                "${R1_CE_ROOT}/runtime/spu/spu_interp.c"
                "${sdk}/runtime/syscalls/sys_event.c")
            list(APPEND migrated "${channels}" "${CMAKE_CURRENT_SOURCE_DIR}/ce_spu_trace.c")
            foreach(unit IN LISTS migrated)
                if(unit IN_LIST channels OR unit MATCHES "^${R1_CE_ROOT}/(runtime/spu/|runtime/syscalls/(spu_|lv2_register)|libs/spurs/)")
                    set_property(SOURCE "${unit}" TARGET_DIRECTORY ps3recomp_runtime PROPERTY
                        INCLUDE_DIRECTORIES "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/runtime/spu"
                        "${R1_CE_ROOT}/runtime/ppu" "${R1_CE_ROOT}/runtime/syscalls" "${R1_CE_ROOT}/libs/spurs")
                    set_property(SOURCE "${unit}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
                        COMPILE_DEFINITIONS g_ps3_ft=r1_ce_ps3_ft)
                endif()
            endforeach()
        endif()
        set_property(TARGET ps3recomp_runtime PROPERTY SOURCES "${migrated}")
        add_executable(test_ce_services EXCLUDE_FROM_ALL test_ce_services.c)
        target_include_directories(test_ce_services BEFORE PRIVATE "${R1_CE_ROOT}/include" "${R1_CE_ROOT}/libs")
        target_link_libraries(test_ce_services PRIVATE ps3recomp_runtime)
        add_test(NAME r1_ce_services COMMAND test_ce_services)
        if(WIN32)
            add_executable(test_spu_poll_wake EXCLUDE_FROM_ALL
                "${sdk}/runtime/spu/tests/test_spu_poll_wake.c")
            add_test(NAME r1_spu_poll_wake COMMAND test_spu_poll_wake)
            add_test(NAME r1_spu_poll_wake_off COMMAND test_spu_poll_wake off)
            add_executable(test_spu_census EXCLUDE_FROM_ALL test_spu_census.c)
            add_test(NAME r1_spu_census COMMAND test_spu_census)
            add_test(NAME r1_spu_census_off COMMAND test_spu_census off)
            set_tests_properties(r1_spu_census PROPERTIES ENVIRONMENT "R1_SPU_INTERP_CENSUS=1")
            set_tests_properties(r1_spu_census_off PROPERTIES ENVIRONMENT "R1_SPU_INTERP_CENSUS=0")
        endif()
        list(JOIN migrated "\n" sources)
        file(CONFIGURE OUTPUT runtime-sources.txt CONTENT "@sources@\n" @ONLY)
    endif()
    include(native_game.cmake)
endif()
