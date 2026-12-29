file(READ "${generated}/rsx_draw_engine.c" engine)
r1_hook(engine "u32 n_packets;" "u32 n_packets, n_immediate, cap_immediate, inline_dropped_at_begin;
    u32 immediate_method;
    float (*immediate)[RSX_DSP_NUM_VERTEX_ATTR][4];")
r1_hook(engine "dc.n_arr = dc.n_idx = dc.n_packets = 0;"
    "dc.n_arr = dc.n_idx = dc.n_packets = dc.n_immediate = 0;
    dc.inline_dropped_at_begin = g.rsx.inline_dropped;")
r1_hook(engine "free(dc.verts);" "free(dc.verts); free(dc.immediate);")
r1_hook(engine "if (!eng_vc_enabled() || g_rsx_capture_on || dc.inl"
    "if (dc.n_immediate || !eng_vc_enabled() || g_rsx_capture_on || dc.inl")
r1_hook(engine "/* The index bytes are hashed before they are read;" [=[
if (dc.n_immediate) {
        dc.layout = *layout;
        if (!dc.fetch_ok || dc.n_arr || dc.n_idx || dc.inl_bytes ||
            dc.inline_dropped_at_begin != g.rsx.inline_dropped ||
            !dc_reserve_verts((u64)dc.n_immediate * layout->stride)) {
            dc.fetch_ok = 0;
            return;
        }
        for (u32 v = 0; v < dc.n_immediate; ++v)
            for (u32 slot = 0; slot < layout->count; ++slot)
                memcpy(dc.verts + (u64)v * layout->stride + slot * 16u,
                       dc.immediate[v][layout->attrs[slot]], 16u);
        dc.n_source_refs = dc.n_verts = dc.n_immediate;
        return;
    }
    /* The index bytes are hashed before they are read;]=])
r1_hook(engine "if (!stride || bytes < stride) return;"
    "dc.inl_bytes = bytes;
    if (!stride || bytes < stride) return;")
# Both the FIFO direct-store view and method_run use this classification.
r1_hook(engine "s_run_class[m >> 2] = c;"
    "if (m >= 0x1C00u && m < 0x1D00u) c = ENG_RUN_CALL;
        s_run_class[m >> 2] = c;")
r1_hook(engine "static void sink_draw_arrays(" "#include \"${CMAKE_CURRENT_SOURCE_DIR}/immediate.inc\"
static void sink_draw_arrays(")
r1_hook(engine "rsx_dispatch_method(&g.rsx, m, arg);"
    "rsx_dispatch_method(&g.rsx, m, arg);
    r1_register_vertex(&g.rsx, m);")
if(R1_CE_PASS_TRACE)
    r1_hook(engine "r1_attempt(r1_outcome," "if (dc.n_immediate) {
            extern void r1_immediate_note(u32,u32,u32);
            r1_immediate_note(dc.immediate_method,dc.n_immediate,dc.n_verts);
        }
        r1_attempt(r1_outcome,")
    r1_hook(vk_source "#include \"${CMAKE_CURRENT_SOURCE_DIR}/pass_trace.inc\""
        "#include \"${CMAKE_CURRENT_SOURCE_DIR}/pass_trace.inc\"
        void r1_immediate_note(u32 method,u32 snapshots,u32 converted) {
            r1_note(\"immediate\",method,snapshots,converted);
        }")
endif()
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
