# Only for the isolated Windows host, after add_subdirectory(title_sdk).
function(_r1_audio_section section start stop)
    if(ARGC GREATER 3)
        set(title "${${ARGV3}}")
    endif()
    string(FIND "${title}" "${start}" first)
    if(first GREATER_EQUAL 0)
        string(SUBSTRING "${title}" ${first} -1 title)
        string(FIND "${title}" "${stop}" size)
    endif()
    if(first LESS 0 OR size LESS_EQUAL 0)
        message(FATAL_ERROR "Missing R1 audio adapter section: ${section}")
    endif()
    string(SUBSTRING "${title}" 0 ${size} snippet)
    set(${section} "${snippet}" PARENT_SCOPE)
endfunction()

function(r1_ce_audio)
    get_target_property(root ps3recomp_runtime SOURCE_DIR)
    get_target_property(units ps3recomp_runtime SOURCES)
    if(NOT root STREQUAL sdk OR NOT IS_ABSOLUTE "${R1_CE_ROOT}" OR R1_CE_ROOT STREQUAL sdk)
        message(FATAL_ERROR "R1 CE audio requires separate title SDK and CE roots")
    endif()

    # Adec must honour R1's AC3 word size, output mode and channel map.
    # Vdec owns the title movie texture wait. Neither is a drop-in replacement.
    foreach(path IN ITEMS audio/cellAudio.c codec/cellAtrac.c codec/cellAdec.c codec/cellVdec.c)
        get_filename_component(name "${path}" NAME_WE)
        set(matches "${units}")
        list(FILTER matches INCLUDE REGEX "(^|/)${name}\\.c$")
        if(NOT matches STREQUAL "${sdk}/libs/${path}")
            message(FATAL_ERROR "Unexpected R1 audio/decoder sources for ${path}: ${matches}")
        endif()
    endforeach()

    set(out "${CMAKE_CURRENT_BINARY_DIR}/ce_audio")
    set(old "${sdk}/libs/audio/cellAudio.c")
    set(ce "${R1_CE_ROOT}/libs/audio/cellAudio.c")
    set(atrac "${R1_CE_ROOT}/libs/codec/cellAtrac.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${old}" "${ce}" "${atrac}")
    file(READ "${old}" title)
    file(READ "${ce}" audio)
    file(READ "${atrac}" decoder)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")

    # Keep the SDK's guest-write tracking and SPU reservation checks. CE's
    # private reservation bitmap is not maintained by the R1 runtime.
    foreach(unit IN ITEMS audio decoder)
        r1_hook(${unit} "../../runtime/ppu/ppu_memory.h" "${sdk}/runtime/ppu/ppu_memory.h")
    endforeach()
    r1_hook(audio "../../runtime/ppu/ppu_context.h" "${sdk}/runtime/ppu/ppu_context.h")
    r1_hook(audio "../../runtime/memory/vm.h" "${sdk}/runtime/memory/vm.h")
    r1_hook(decoder "../../third_party/at3_standalone/at3_bridge.h"
        "${sdk}/third_party/at3_standalone/at3_bridge.h")

    if(pin STREQUAL ce_admit_pin)
        _r1_ce_audio_admit()
        _r1_ce_audio_finish()
        return()
    endif()

    # Keep CE's buffer duration, device recovery and mixer clock. Only replace
    # the stream format and Initialize retries with R1's speaker-aware ones.
    _r1_audio_section(layout "/* Host output layout" "/* Per port: did the last block")
    _r1_audio_section(probe "/* Host output channels for cellAudioOut" "\n/* ---")
    _r1_audio_section(format "unsigned dev_ch = 2, dev_mask" "/* Request event-driven mode")
    _r1_audio_section(negotiate "int evented = 1;" "s_wasapi_client->lpVtbl->GetBufferSize(")
    r1_hook(negotiate "if (!s_wasapi_quiet) printf" "printf")
    _r1_audio_section(old_format "WAVEFORMATEX wfx;" "/* Event-driven mode" audio)
    _r1_audio_section(old_init "hr = s_wasapi_client->lpVtbl->Initialize(" "s_wasapi_client->lpVtbl->GetBufferSize(" audio)
    r1_hook(audio "${old_format}" "${format}")
    r1_hook(audio "${old_init}" "${negotiate}")
    r1_hook(audio "/* Output mix buffer (stereo, one block worth) */
static float s_mix_buffer[CELL_AUDIO_BLOCK_SAMPLES * 2];"
        "#include \"${sdk}/libs/audio/audio_chmap.h\"
#include \"${sdk}/libs/audio/audio_limit.h\"
${layout}
${probe}")
    r1_hook(audio "memcpy(buf, stereo_samples, num_samples * 2 * sizeof(float));"
        "memcpy(buf, stereo_samples, (size_t)num_samples * s_out_ch * sizeof(float));")
    r1_hook(audio "CELL_AUDIO_BLOCK_SAMPLES * 2" "CELL_AUDIO_BLOCK_SAMPLES * s_out_ch")
    r1_hook(audio "raw f32le stereo 48 kHz" "raw f32le host channels 48 kHz")

    # Map discrete guest channels before CE clears the block. Keep the movie
    # port's LFE policy, and leave CE's stereo downmix untouched.
    _r1_audio_section(movie_lfe "float lfe_gain = 0.5f;" "\n#if defined(__clang__)")
    _r1_audio_section(discrete "if (oc > 2) {\n            float rows" "            const float dt = (float)s /")
    r1_hook(discrete "float rows" "${movie_lfe}\n            float rows")
    r1_hook(audio "s_mix_buffer (stereo float)" "s_mix_buffer (interleaved host float)")
    r1_hook(audio "memset(s_mix_buffer, 0, sizeof(s_mix_buffer));"
        "const unsigned oc = s_out_ch;\n    memset(s_mix_buffer, 0, sizeof(s_mix_buffer));")
    r1_hook(audio "for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s++) {
            float left, right;" "${discrete}float left, right;")

    # CE's look-ahead limiter has a two-channel delay ring. Use R1's linked
    # gain on wider layouts and discard delayed stereo on layout changes.
    _r1_audio_section(fade "extern volatile long g_ps3_audio_mute_rt;" "/* PORT_AUDIO_LOG")
    _r1_audio_section(controls "volatile long g_ps3_audio_mute_rt = 0;" "/* Host output layout")
    _r1_audio_section(recording "volatile long g_audio_rec_blocks = 0;" "static void audio_mix_one_block(void)")
    r1_hook(audio "static void audio_mix_one_block(void)" "${recording}
static volatile unsigned long s_audio_mix_tid;
unsigned long cellAudio_mix_host_tid(void) { return s_audio_mix_tid; }
static void audio_mix_one_block(void)")
    r1_hook(audio "float* src = port->buffer + block_offset;"
        "float* src = port->buffer + block_offset;\n        if (p == 0) audio_rec_block(src, nch);")
    r1_hook(audio "SetThreadDescription(GetCurrentThread(), L\"cellAudio mixer\");"
        "s_audio_mix_tid = GetCurrentThreadId();\n      SetThreadDescription(GetCurrentThread(), L\"cellAudio mixer\");")
    _r1_audio_section(headroom "{ int fr = s_audio_full_range;" "/* Resistance port: limiter")
    _r1_audio_section(post "if (g_port_volume_pct < 0) {" "/* Clip to [-1.0, 1.0]")
    _r1_audio_section(stamp "u64 ts = s_ports[portNum].ts_us;" "vm_write64(stamp_ea, t);")
    r1_hook(audio "static volatile int s_host_silenced" "
#include \"${sdk}/include/ps3emu/port_pc_extras.h\"
#include \"${sdk}/libs/audio/audio_post.h\"
${fade}
${controls}
static volatile int s_host_silenced")
    if(NOT audio MATCHES "mute = getenv\\(\"PS3_MUTE\"\\) \\? 1 : 0;")
        message(FATAL_ERROR "CE device mute contract changed")
    endif()
    r1_hook(audio "(mute || s_host_silenced)" "(mute || s_host_silenced || port_mute_now())")
    r1_hook(audio "if (limiter) {" "${headroom}static unsigned mask;
    static float gain = 1.0f;
    static int lim_ready;
    if (mask != s_chmap.mask) {
        gain = 1.0f;
        lim_ready = 0;
        mask = s_chmap.mask;
    }
    if (limiter && oc > 2) {
        audio_limit_block_smooth(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, oc, &gain);
    } else if (limiter) {")
    r1_hook(audio "static audio_limiter lim;\n        static int lim_ready;" "static audio_limiter lim;")
    r1_hook(audio "audio_hard_clip(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);"
        "${post}audio_hard_clip(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES * oc / 2);")
    r1_hook(audio "if (g_audio_hold == 2)" "if (g_audio_hold == 2 || g_ps3_host_paused)")

    # Movie ports start long after init. Anchor tags to actual consumption
    # on the title clock, not the CE video clock plus time since audio init.
    r1_hook(audio "u64                  read_index;" "u64 ts_us;\n    u64 read_index;")
    r1_hook(audio "port->read_index  = 0;" "port->ts_us = 0;\n    port->read_index = 0;")
    r1_hook(audio "port->read_index++;" "port->read_index++;\n        { extern uint64_t ps3_guest_system_time_us(void); port->ts_us = ps3_guest_system_time_us(); }")
    r1_hook(audio "ps3_system_time_us(" "ps3_guest_system_time_us(")
    r1_hook(audio "u64 global_counter = s_ports[portNum].read_index;
    mutex_unlock(&s_audio_mutex);
    if (tag > global_counter)
        return CELL_AUDIO_ERROR_TAG_NOT_FOUND;

    u64 t = s_audio_start_us + tag * 256000000ULL / 48000ULL;" "u64 global_counter = s_ports[portNum].read_index;\n    ${stamp}")

    r1_hook(audio "static void audio_stop_mix_thread(void)"
        "static int audio_stop_mix_thread(void)")
    r1_hook(audio "        WaitForSingleObject(s_mix_thread, 2000);"
        "        if (WaitForSingleObject(s_mix_thread, 2000) != WAIT_OBJECT_0) return 0;")
    r1_hook(audio "        s_mix_thread_live = 0;\n    }\n#endif\n}"
        "        s_mix_thread_live = 0;\n    }\n#endif\n    return 1;\n}")
    r1_hook(audio "    audio_stop_mix_thread();\n    audio_backend_shutdown();"
        "    if (!audio_stop_mix_thread()) return CELL_AUDIO_ERROR_AUDIOSYSTEM;
    memset(s_notify_queues, 0, sizeof(s_notify_queues));
    audio_backend_shutdown();")
    _r1_ce_audio_finish()
endfunction()

# CE main (3d6585f8) already opens the device layout, maps 5.1/7.1, limits it
# and stamps each port's consumption. Keep R1's controls, recording and clock.
macro(_r1_ce_audio_admit)
    if(NOT audio MATCHES "static float      s_mix_out\\[" OR NOT audio MATCHES "port->ts_us = ps3_system_time_us\\(\\);")
        message(FATAL_ERROR "CE surround output or port stamp contract changed")
    endif()
    _r1_audio_section(fade "extern volatile long g_ps3_audio_mute_rt;" "/* PORT_AUDIO_LOG")
    _r1_audio_section(controls "volatile long g_ps3_audio_mute_rt = 0;" "/* Host output layout")
    _r1_audio_section(recording "volatile long g_audio_rec_blocks = 0;" "static void audio_mix_one_block(void)")
    _r1_audio_section(headroom "{ int fr = s_audio_full_range;" "/* Resistance port: limiter")
    _r1_audio_section(post "if (g_port_volume_pct < 0) {" "/* Clip to [-1.0, 1.0]")
    # One buffer per layout: CE plays s_mix_out when wider than stereo.
    r1_hook(post "if (oc > 2) audio_chmap_apply_volume(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, &s_chmap, g_port_volume_pct / 100.0f, g_port_audio_mono);
    else pcx_audio_apply(" "if (oc > 2) { for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * oc; i++) r1_out[i] *= g_port_volume_pct / 100.0f; }
    else pcx_audio_apply(")
    string(REPLACE "s_mix_buffer" "r1_out" post "${post}")
    string(REPLACE "s_mix_buffer" "r1_out" headroom "${headroom}")
    r1_hook(audio "static void audio_mix_one_block(void)" "${recording}
static volatile unsigned long s_audio_mix_tid;
unsigned long cellAudio_mix_host_tid(void) { return s_audio_mix_tid; }
static void audio_mix_one_block(void)")
    r1_hook(audio "float* src = port->buffer + block_offset;"
        "float* src = port->buffer + block_offset;\n        if (p == 0) audio_rec_block(src, nch);")
    r1_hook(audio "SetThreadDescription(GetCurrentThread(), L\"cellAudio mixer\");"
        "s_audio_mix_tid = GetCurrentThreadId();\n      SetThreadDescription(GetCurrentThread(), L\"cellAudio mixer\");")
    r1_hook(audio "static volatile int s_host_silenced" "
#include \"${sdk}/include/ps3emu/port_pc_extras.h\"
#include \"${sdk}/libs/audio/audio_post.h\"
${fade}
${controls}
static volatile int s_host_silenced")
    if(NOT audio MATCHES "mute = getenv\\(\"PS3_MUTE\"\\) \\? 1 : 0;")
        message(FATAL_ERROR "CE device mute contract changed")
    endif()
    r1_hook(audio "(mute || s_host_silenced)" "(mute || s_host_silenced || port_mute_now())")
    r1_hook(audio "    /* The 5.1 / 7.1 output: its own peak limiter" "    float* const r1_out = oc > 2 ? s_mix_out : s_mix_buffer;
    ${headroom}${post}
    /* The 5.1 / 7.1 output: its own peak limiter")
    r1_hook(audio "if (g_audio_hold == 2)" "if (g_audio_hold == 2 || g_ps3_host_paused)")
    r1_hook(audio "ps3_system_time_us(" "ps3_guest_system_time_us(")
    r1_hook(audio "static void audio_stop_mix_thread(void)"
        "static int audio_stop_mix_thread(void)")
    r1_hook(audio "        WaitForSingleObject(s_mix_thread, 2000);"
        "        if (WaitForSingleObject(s_mix_thread, 2000) != WAIT_OBJECT_0) return 0;")
    r1_hook(audio "        s_mix_thread_live = 0;\n    }\n#endif\n}"
        "        s_mix_thread_live = 0;\n    }\n#endif\n    return 1;\n}")
    r1_hook(audio "    audio_stop_mix_thread();\n    audio_backend_shutdown();"
        "    if (!audio_stop_mix_thread()) return CELL_AUDIO_ERROR_AUDIOSYSTEM;
    memset(s_notify_queues, 0, sizeof(s_notify_queues));
    audio_backend_shutdown();")
endmacro()

macro(_r1_ce_audio_finish)
    file(CONFIGURE OUTPUT "${out}/cellAudio.c" CONTENT "@audio@" @ONLY)
    file(CONFIGURE OUTPUT "${out}/cellAtrac.c" CONTENT "@decoder@" @ONLY)
    foreach(pair IN ITEMS audio/cellAudio codec/cellAtrac)
        get_filename_component(name "${pair}" NAME)
        get_filename_component(dir "${pair}" DIRECTORY)
        list(REMOVE_ITEM units "${sdk}/libs/${pair}.c")
        list(APPEND units "${out}/${name}.c")
        set_property(SOURCE "${out}/${name}.c" TARGET_DIRECTORY ps3recomp_runtime
            PROPERTY INCLUDE_DIRECTORIES "${R1_CE_ROOT}/libs/${dir};${R1_CE_ROOT}/include")
    endforeach()
    list(FILTER units EXCLUDE REGEX "/libs/audio/audio_out\\.cpp$|/third_party/soundtouch/source/SoundTouch/[^/]+\\.cpp$")
    set_property(TARGET ps3recomp_runtime PROPERTY SOURCES "${units}")
endmacro()
