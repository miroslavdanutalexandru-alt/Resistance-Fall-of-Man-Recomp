# Extract only the title's AC3 parameter, output and diagnostic policy.
function(_r1_adec_section result source start stop)
    string(FIND "${${source}}" "${start}" pos)
    if(pos GREATER_EQUAL 0)
        string(SUBSTRING "${${source}}" ${pos} -1 tail)
        string(FIND "${tail}" "${stop}" len)
    endif()
    if(pos LESS 0 OR len LESS_EQUAL 0)
        message(FATAL_ERROR "Missing ${source} Adec section: ${start} ... ${stop}")
    endif()
    string(SUBSTRING "${tail}" 0 ${len} section)
    set(${result} "${section}" PARENT_SCOPE)
endfunction()

function(r1_ce_adec output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(path libs/codec/cellAdec.c)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${sdk}/${path}" "${R1_CE_ROOT}/${path}")
    file(READ "${sdk}/${path}" title)
    file(READ "${R1_CE_ROOT}/${path}" ce)
    foreach(header IN ITEMS ppu/ppu_memory.h ppu/ppu_context.h memory/vm.h)
        r1_hook(ce "../../runtime/${header}" "${sdk}/runtime/${header}")
    endforeach()
    r1_hook(ce "../guest_struct.h" "${sdk}/libs/guest_struct.h")
    _r1_adec_section(intro ce " * ffmpeg_runtime.c," " */\n\n#include")
    r1_hook(ce "${intro}" " * ffmpeg_runtime.c) into R1's requested big-endian PCM format.\n")
    _r1_adec_section(layout ce "/* PCM per AU," "/* Guest-visible scratch")
    _r1_adec_section(defaults title "#define ADEC_PCM_SAMPLES" "/* Guest-visible scratch")
    r1_hook(ce "${layout}" "${defaults}")
    _r1_adec_section(scratch ce "/* The PCM block is up to" "/* The codec info block")
    _r1_adec_section(small title "#define ADEC_PCM_EA" "/* The codec info block")
    _r1_adec_section(big title "#define ADEC_BIG_EA" "#define ADEC_BIG_BYTES")
    r1_hook(ce "${scratch}" "${small}${big}")
    # CE fa596acd ported the CellAdecParamAc3 handling too; the title's copy below replaces it.
    string(FIND "${ce}" "    int ac3Param;" ce_param)
    if(ce_param GREATER_EQUAL 0)
        _r1_adec_section(ce_fields ce "    /* CellAdecParamAc3 from StartSeq" "} AdecSlot;")
        r1_hook(ce "${ce_fields}" "")
        _r1_adec_section(ce_params ce "    /* CellAdecParamAc3 (RPCS3 cellAdec.h)" "    s_adec[handle].seqStarted = 1;")
        r1_hook(ce "${ce_params}" "")
    endif()
    _r1_adec_section(fields title "    u8   wordSize;" "    u32  pcmBytes;")
    r1_hook(ce "    void* ff;" "${fields}    void* ff;")

    # The guest, not the compressed frame header, determines silence size too.
    _r1_adec_section(parser ce " * AC3 frame header:" " * libavcodec back end")
    r1_hook(ce "${parser}" "")
    _r1_adec_section(params title "    AdecSlot* a = &s_adec[handle];\n    const u32 pe" "#ifdef PS3RECOMP_FFMPEG_RUNTIME")
    r1_hook(params "ADEC_AC3_TYPE" "CELL_ADEC_TYPE_AC3")
    r1_hook(ce "    s_adec[handle].seqStarted = 1;" "${params}#ifdef PS3RECOMP_FFMPEG_RUNTIME
        const char* e = getenv(\"ADEC_AC3\");
        if (!a->ff && !(e && atoi(e) == 0) && ps3_ffmpeg_get()) {
            a->ff = adec_ff_open(a->codecType);
            printf(\"[cellAdec] AC3 decoder %s\\n\", a->ff ? \"open (libavcodec)\" : \"unavailable -- silence\");
        }
#endif
    }
    s_adec[handle].seqStarted = 1;")
    r1_hook(ce "            s_adec[i].ff     = adec_ff_open(codec_type);" "")
    _r1_adec_section(open_log ce "            printf(\"[cellAdec] Open ->" "            return CELL_OK;")
    _r1_adec_section(title_log title "            printf(\"[cellAdec] Open ->" "            return CELL_OK;")
    r1_hook(ce "${open_log}" "${title_log}")

    # Keep CE's decoder lifetime, padded packet submission and per-slot AU
    # snapshot. Return one frame per AC3 AU to the title's output converter.
    _r1_adec_section(buffer ce "    u32* pcm;" "} AdecFf;")
    r1_hook(ce "${buffer}" "")
    r1_hook(ce "    free(d->pcm);" "")
    r1_hook(ce "        printf(\"[cellAdec] libavcodec has no AC3 decoder; silence\\n\");" "")
    r1_hook(ce "        printf(\"[cellAdec] could not open the libavcodec AC3 decoder; silence\\n\");" "")
    r1_hook(ce "    d->pcm = (u32*)malloc(ADEC_PCM_MAX_BYTES);" "    if (d->ctx) d->ctx->thread_count = 1;")
    r1_hook(ce "!d->frame || !d->pcm ||" "!d->frame ||")
    _r1_adec_section(samples ce "static float adec_ff_sample(" "    AdecFf* d = (AdecFf*)p;")
    r1_hook(ce "${samples}" "static AVFrame* adec_ff_decode(void* p, const u8* au, u32 size)\n{\n")
    _r1_adec_section(convert ce "    u32 out = 0;" "#else /* !PS3RECOMP_FFMPEG_RUNTIME */")
    r1_hook(ce "${convert}" "    if (r >= 0 && ff->avcodec_receive_frame(d->ctx, d->frame) >= 0)
        return d->frame;
    static int _n = 0;
    if (PS3_LOG_FIRST(_n, 4)) printf(\"[cellAdec] AC3 decode failed (size %u)%c\", size, 10);
    return NULL;
}

")
    _r1_adec_section(stub ce "static u32   adec_ff_decode(" "#endif /* PS3RECOMP_FFMPEG_RUNTIME */")
    r1_hook(ce "${stub}" "")
    r1_hook(ce "static void* adec_ff_open(u32 codec_type) { (void)codec_type; return NULL; }" "")
    _r1_adec_section(format title "    static const u8 mode_ch" "#ifdef PS3RECOMP_FFMPEG_RUNTIME")
    _r1_adec_section(map title "            const int nch =" "            ff->av_frame_unref(f);")
    _r1_adec_section(write title "    const u32 n = frames * nout;" "s32 cellAdecDecodeAu(")
    r1_hook(ce "s32 cellAdecDecodeAu(" "static u32 adec_output(AdecSlot* a, const u8* data, u32 size, u32 dst)
{
${format}#ifdef PS3RECOMP_FFMPEG_RUNTIME
    if (a->ff && data) {
        AVFrame* f = adec_ff_decode(a->ff, data, size);
        if (f) {
${map}            ((AdecFf*)a->ff)->ff->av_frame_unref(f);
        }
    }
#else
    (void)data; (void)size;
#endif
${write}s32 cellAdecDecodeAu(")
    _r1_adec_section(log ce "    printf(\"[cellAdec] DecodeAu(" "    /* The AC3 bytes")
    _r1_adec_section(limit title "    /* Resistance port: logs" "          printf(\"[cellAdec] DecodeAu(")
    r1_hook(ce "${log}" "${limit}${log}      } }\n")
    r1_hook(ce "au_size <= 0x10000u" "au_size <= 4096u")
    _r1_adec_section(pcm ce "    /* Step 2: the PCM." "        a->pcmBytes = bytes;")
    r1_hook(ce "${pcm}" "    a->auCount++;
    {
        const u32 it = a->itemEa;
        u32 bytes = ADEC_PCM_BYTES;
        if (a->codecType == CELL_ADEC_TYPE_AC3) {
            a->pcmEa = ADEC_BIG_EA(handle);
            bytes = adec_output(a, data, au_size, a->pcmEa);
        } else {
            vm_memset(a->pcmEa, 0, bytes);
        }
")
    r1_hook(ce "        vm_write32(bsi + 0x14, bytes);" "        vm_write32(bsi, a->codecType);
        vm_write32(bsi + 0x14, bytes);")
    r1_hook(ce "            frames = (u32)ns;" [=[            frames = (u32)ns;
            if (ns > 0 && getenv("R1_CE_MOVIE_COUNTS"))
                fprintf(stderr, "[r1-movie] PCM samples=%d channels=%d\n", ns, nch);]=])
    set(unit "${CMAKE_CURRENT_BINARY_DIR}/ce_adec/cellAdec.c")
    file(CONFIGURE OUTPUT "${unit}" CONTENT "@ce@" @ONLY)
    set(${output} "${unit}" PARENT_SCOPE)
endfunction()
