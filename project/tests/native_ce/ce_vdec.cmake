function(_r1_vdec_slice output unit start stop)
    string(FIND "${${unit}}" "${start}" first)
    if(first GREATER_EQUAL 0)
        string(SUBSTRING "${${unit}}" ${first} -1 tail)
        string(FIND "${tail}" "${stop}" size)
    endif()
    if(first LESS 0 OR size LESS_EQUAL 0)
        message(FATAL_ERROR "Missing ${unit} Vdec boundary: ${start} ... ${stop}")
    endif()
    string(SUBSTRING "${tail}" 0 ${size} part)
    set(${output} "${part}" PARENT_SCOPE)
endfunction()

function(r1_ce_vdec output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    if(NOT IS_ABSOLUTE "${R1_CE_ROOT}" OR R1_CE_ROOT STREQUAL sdk)
        message(FATAL_ERROR "Vdec requires an independent CE checkout")
    endif()
    set(host_path "${sdk}/libs/codec/cellVdec.c")
    set(ce_path "${R1_CE_ROOT}/libs/codec/cellVdec.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${host_path}" "${ce_path}")
    file(READ "${host_path}" host)
    file(READ "${ce_path}" ce)

    # R1 exports slot zero to the title, including in every guest callback.
    _r1_vdec_slice(handles ce "/* The handle the guest sees" "/* Deliver a vdec message")
    _r1_vdec_slice(movie host "/* v126:" "/* Deliver a vdec message")
    r1_hook(ce "${handles}" "#define VDEC_HANDLE_OF(slot) ((CellVdecHandle)(slot))
#define VDEC_SLOT_OF(h) ((u32)(h))
${movie}")
    _r1_vdec_slice(log_headers ce "#include \"../../runtime/ps3_log.h\"" "#ifdef _WIN32")
    r1_hook(ce "${log_headers}" "#include <time.h>\n\n")

    # Keep CE's trailing-picture drain, but never count time spent paused.
    r1_hook(ce "    u64 lastAuMs;" "    long idleGen;\n    u64 lastAuMs;")
    r1_hook(ce "        v->lastAuMs = vdec_now_ms();"
        "        v->idleGen = g_ps3_host_pause_gen;\n        v->lastAuMs = vdec_now_ms();")
    r1_hook(ce "            int drained = 0;" [=[            int drained = 0;
            extern volatile int g_ps3_host_paused;
            const long gen = g_ps3_host_pause_gen;
            if (g_ps3_host_paused || v->idleGen != gen) {
                v->idleGen = gen;
                if (v->lastAuMs) v->lastAuMs = vdec_now_ms();
                VDEC_UNLOCK();
                continue;
            }]=])
    r1_hook(ce "            s_vdec[i].ff = vdec_ff_open(codec_type);"
        "            s_vdec[i].ff = vdec_ff_open(codec_type);\n            s_vdec_endseq_ms = 0;")
    r1_hook(ce "s_vdec[handle].in_use = 0;" "s_vdec[handle].in_use = 0;\n    s_vdec_endseq_ms = 0;")
    _r1_vdec_slice(reset host "vdec_tr_reset();   /* a new movie" "    if (s_vdec[handle].ff)")
    r1_hook(ce "s_vdec[handle].seqStarted = 1;\n" "${reset}")
    r1_hook(ce "s_vdec[handle].seqStarted = 0;"
        "s_vdec[handle].seqStarted = 0;\n    s_vdec_endseq_ms = ps3_ms_now();")

    # R1's demuxer also marks a missing timestamp in the low word alone.
    # CE main carries that rule itself (VDEC_PTS_SYNTH).
    if(NOT pin STREQUAL ce_admit_pin)
        _r1_vdec_slice(pts host "    /* Resistance port (v192)" "    q->item.userData")
        _r1_vdec_slice(old ce "    const u64 pts = au->pts" "    q->item.userData")
        r1_hook(ce "${old}" "${pts}")
    elseif(NOT ce MATCHES "s_synth && \\(u32\\)au->pts == 0xFFFFFFFFu")
        message(FATAL_ERROR "CE Vdec low-word timestamp rule changed")
    endif()
    _r1_vdec_slice(activity host "    /* Resistance port: one line per AU" "#if defined(__clang__)")
    _r1_vdec_slice(old ce "    /* A player whose decoder is full" "    if (v->ff)")
    r1_hook(ce "${old}" "${activity}\n")
    _r1_vdec_slice(busy host "            const unsigned long long now = ps3_ms_now();" "            return (s32)CELL_VDEC_ERROR_BUSY;")
    set(check "if (v->qCount >= VDEC_BUSY_AT) {\n")
    r1_hook(ce "${check}" "${check}${busy}")
    r1_hook(ce "        v->auCount++;" "        s_vdec_busy_since[handle] = 0;\n        v->auCount++;")
    r1_hook(ce "        if (au.size)   /*" "        const unsigned long long t0 = vdec_us_now();\n        if (au.size)   /*")
    r1_hook(ce "        v->idleDrained = 0;" "        if (au.size) vdec_st_max(&s_vdec_st_dec_us, t0);\n        v->idleDrained = 0;")

    # The R1 renderer waits at texture upload. A second wait in GetPicture
    # would block the producer that is supposed to wake it.
    _r1_vdec_slice(wait ce "/* An ARGB / RGBA picture" "s32 cellVdecGetPicture(")
    r1_hook(ce "${wait}" "")
    foreach(slot IN ITEMS v "&s_vdec[handle]")
        r1_hook(ce "vdec_wait_for_renderer(${slot}, dst, vm_read32(fmt_ea + 0));" "")
    endforeach()
    _r1_vdec_slice(copy host "    if (dst) {                                         /* NULL: a skip */" "    free(q->yuv);")
    _r1_vdec_slice(old ce "    if (dst)                                           /* NULL: a skip */" "    free(q->yuv);")
    r1_hook(ce "${old}" "${copy}")
    r1_hook(ce "        s_vdec_st_taken++;" [=[        s_vdec_st_taken++;
        if (q->yuv && getenv("R1_CE_MOVIE_COUNTS"))
            fprintf(stderr, "[r1-movie] picture %ux%u\n", q->item.width, q->item.height);]=])

    set(path "${CMAKE_CURRENT_BINARY_DIR}/ce_vdec/cellVdec.c")
    file(CONFIGURE OUTPUT "${path}" CONTENT "@ce@" @ONLY)
    set_property(SOURCE "${path}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
        INCLUDE_DIRECTORIES "${sdk}/libs/codec" "${sdk}/include")
    set_property(SOURCE "${path}" TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
        COMPILE_DEFINITIONS R1_NATIVE_CE_HOST=1)
    set(${output} "${path}" PARENT_SCOPE)
endfunction()
