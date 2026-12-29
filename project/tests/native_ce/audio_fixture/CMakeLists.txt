cmake_minimum_required(VERSION 3.22)
project(R1AudioFixture LANGUAGES C CXX)
get_filename_component(sdk "${CMAKE_CURRENT_SOURCE_DIR}/../../../../ps3recomp" ABSOLUTE)
set(R1_CE_ROOT "" CACHE PATH "Pinned CE source")
set(R1_CHIMERA_ROOT "" CACHE PATH "" FORCE)
add_subdirectory("${sdk}" title_sdk EXCLUDE_FROM_ALL)
include(../ce_audio.cmake)
if(TEST_DUPLICATE)
    target_sources(ps3recomp_runtime PRIVATE "${R1_CE_ROOT}/libs/audio/cellAudio.c")
endif()
r1_ce_audio()
get_target_property(units ps3recomp_runtime SOURCES)
foreach(name IN ITEMS cellAudio cellAtrac)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/ce_audio/${name}.c")
    if(NOT source IN_LIST units)
        message(FATAL_ERROR "Missing ${name}")
    endif()
    get_source_file_property(includes "${source}" TARGET_DIRECTORY ps3recomp_runtime INCLUDE_DIRECTORIES)
    add_library(${name} OBJECT "${source}")
    target_include_directories(${name} PRIVATE ${includes} "${sdk}/include")
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
endforeach()

enable_testing()
file(READ "${CMAKE_CURRENT_BINARY_DIR}/ce_audio/cellAudio.c" title)
_r1_audio_section(stop_mixer "static int audio_stop_mix_thread(void)" "\n}")
_r1_audio_section(open_stream "unsigned dev_ch = 2, dev_mask" "s_wasapi_client->lpVtbl->GetBufferSize(")
_r1_audio_section(mixer "static inline float ld_be_f32(" "static void audio_notify_event_queues(")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/ports.c" ports)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ports.c")
_r1_audio_section(stubs "uint8_t *vm_base;" "enum { PARAM" ports)
string(FIND "${title}" "static void audio_backend_submit(" submit REVERSE)
if(submit LESS 0)
    message(FATAL_ERROR "Missing WASAPI submit function")
endif()
string(SUBSTRING "${title}" 0 ${submit} prefix)
string(SUBSTRING "${title}" ${submit} -1 title)
_r1_audio_section(body "static void audio_backend_submit(" "\n}")
string(FIND "${prefix}" "#if AUDIO_BACKEND_SDL2" split REVERSE)
string(SUBSTRING "${prefix}" 0 ${split} state)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/device.inc" CONTENT "@state@
@stop_mixer@
}
static IAudioClient *s_wasapi_client;
static IAudioRenderClient *s_wasapi_render;
static UINT32 s_wasapi_buf_frames;
static HANDLE s_wasapi_event;
static int open_stream(void) {
    HRESULT hr;
    @open_stream@
    return 0;
}
@stubs@
@mixer@
@body@
}" @ONLY)
add_executable(test_audio_mute test_audio_mute.c "${R1_CE_ROOT}/runtime/platform/env_cache.c")
target_link_libraries(test_audio_mute PRIVATE ole32)
target_include_directories(test_audio_mute PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
    "${R1_CE_ROOT}/libs/audio" "${R1_CE_ROOT}/include" "${sdk}/include")
target_compile_definitions(test_audio_mute PRIVATE _CRT_SECURE_NO_WARNINGS)
add_test(NAME audio_mute COMMAND test_audio_mute)
add_test(NAME audio_shutdown COMMAND test_audio_mute shutdown)
set_tests_properties(audio_shutdown PROPERTIES TIMEOUT 8)
add_test(NAME audio_unmuted COMMAND test_audio_mute unmuted)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/logs")
foreach(mode IN ITEMS surround swap forced)
    add_test(NAME audio_${mode} COMMAND test_audio_mute ${mode})
    set_tests_properties(audio_${mode} PROPERTIES ENVIRONMENT
        "PORT_AUDIO_CHANNELS=auto;PORT_AUDIO_SWAP_SURROUND=0;AUDIO_LIMITER=1;AUDIO_DOWNMIX=1;AUDIO_LAG_BLOCKS=0;PORT_AUDIO_HFCUT=0;AUDIO_P1_LFE=0")
endforeach()
