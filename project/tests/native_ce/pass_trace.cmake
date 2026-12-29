file(READ "${generated}/rsx_draw_engine.c" engine)
include("${CMAKE_CURRENT_SOURCE_DIR}/nv3089_trace.cmake")
r1_hook(engine "static void eng_draw_trace(" "static const char* r1_outcome;\nstatic void eng_draw_trace(")
r1_hook(engine "static u32 eng_pipe_poll(eng_pipeline* p, int wait)"
    "static int r1_pending;\nstatic u32 eng_pipe_poll(eng_pipeline* p, int wait)")
r1_hook(engine "if (!__atomic_load_n(&p->job->done, __ATOMIC_ACQUIRE)) return 0;"
    "if (!__atomic_load_n(&p->job->done, __ATOMIC_ACQUIRE)) { r1_pending = 1; return 0; }")
r1_hook(engine "g.pipelines[g.n_pipelines].pending = job ? 1 : 0;"
    "r1_pending = job != NULL;\n    g.pipelines[g.n_pipelines].pending = job ? 1 : 0;")
r1_hook(engine "eng_ring_draw(outcome, prim, indexed, n_draw, pipeline, tex_mask);"
    "r1_outcome = outcome;\n    eng_ring_draw(outcome, prim, indexed, n_draw, pipeline, tex_mask);")
r1_hook(engine "sink_end_impl(user, r);" [=[
    extern int r1_nv_active(void);
    extern void r1_attempt(const char*,u32,u32,u32,u32,u32,u32);
    r1_pending = 0;
    r1_outcome = NULL;
    sink_end_impl(user, r);
    if (r1_nv_active()) {
        rsx_dsp_surface sf;
        rsx_dsp_get_surface(&g.rsx, &sf);
        const u32 sel = sf.color_target == CELL_GCM_SURFACE_TARGET_1;
        r1_attempt(r1_outcome, sf.color_location[sel], sf.color_offset[sel], sf.color_target,
                   rsx_dsp_reg(&g.rsx,0x08e4u), rsx_dsp_reg(&g.rsx,0x1a00u),
                   rsx_dsp_reg(&g.rsx,0x1a0cu) >> 31);
    }]=])
string(FIND "${engine}" "static void sink_end_impl(void* user, const rsx_dispatch* r)\n{" first)
string(FIND "${engine}" "/* What a CLEAR_SURFACE may write" last)
if(first LESS 0 OR last LESS_EQUAL first)
    message(FATAL_ERROR "Missing R1 sink boundaries")
endif()
math(EXPR span "${last} - ${first}")
string(SUBSTRING "${engine}" ${first} ${span} sink)
string(SUBSTRING "${engine}" 0 ${first} before_sink)
string(SUBSTRING "${engine}" ${last} -1 after_sink)
string(REPLACE ";" "|" sink_check "${sink}")
string(REGEX MATCHALL "return[ \t]*[|]" exits "${sink_check}")
list(LENGTH exits exit_count)
if(NOT exit_count EQUAL 15)
    message(FATAL_ERROR "Review changed R1 sink exit coverage: ${exit_count}")
endif()
r1_hook(sink "if (!g.ready || !dc.n_packets) return;"
    "if (!g.ready || !dc.n_packets) { r1_outcome = !g.ready ? \"DROP-not-ready\" : \"DROP-no-packets\"; return; }")
r1_hook(sink "nskip, sk_sf, sk_df);" "nskip, sk_sf, sk_df);\n          r1_outcome = \"DROP-skip-blend\";")
r1_hook(sink "if (fh && fh == want[k]) return;" "if (fh && fh == want[k]) { r1_outcome = \"DROP-skip-fp\"; return; }")
r1_hook(sink "(unsigned long long)fh, (double)c[3]);" "(unsigned long long)fh, (double)c[3]);\n              r1_outcome = \"DROP-dim-quad\";")
r1_hook(sink "g.surfaces[target].feedback_alpha = 0;\n                return;"
    "g.surfaces[target].feedback_alpha = 0;\n                r1_outcome = \"DROP-blank-post\"; return;")
r1_hook(sink "if (!dc_reserve_indices(n_draw)) return;" "if (!dc_reserve_indices(n_draw)) { r1_outcome = \"DROP-indices\"; return; }")
r1_hook(sink "if (!n) return;" "if (!n) { r1_outcome = \"DROP-fp-buffer\"; return; }")
r1_hook(sink "eng_draw_trace(\"DROP-pipeline\"," "eng_draw_trace(r1_pending ? \"DROP-pending\" : \"DROP-pipeline\",")
set(engine "${before_sink}${sink}${after_sink}")
set(present "g.be->present(g.be->user, g.surfaces[target].handle);")
r1_hook(engine "${present}" "{
        extern void r1_selected(u32,u32,u32,u32,u32,u32);
        extern void r1_selection(u32,u32,u32);
        const eng_display_buffer* display = buffer_id < 8 ? &g.display_buffers[buffer_id] : NULL;
        const int valid = display && display->valid;
        r1_selection(!valid ? 0 : display->location == g.surfaces[target].location &&
                     display->offset == g.surfaces[target].offset ? 1 : 2,
                     valid ? display->location : ~0u,valid ? display->offset : ~0u);
        r1_selected(g.frames,buffer_id,target,g.surfaces[target].location,
                    g.surfaces[target].offset,g.surfaces[target].handle);
    }
    ${present}")
file(CONFIGURE OUTPUT "${generated}/rsx_draw_engine.c" CONTENT "@engine@" @ONLY)
r1_hook(vk_source "static void render_end(void)" "#include \"${CMAKE_CURRENT_SOURCE_DIR}/pass_trace.inc\"\nstatic void render_end(void)")
r1_hook(vk_source "vkCmdEndRendering(s_cmd);\n    s_in_render = 0;"
    "vkCmdEndRendering(s_cmd);\n    s_in_render = 0;\n    r1_pass_end();")
r1_hook(vk_source "if (query) {\n        vkCmdEndQuery" "r1_draw(r, tex_obj);\n    if (query) {\n        vkCmdEndQuery")
r1_hook(vk_source "eng_snap_channels_mark_copy(src,dst,1);" "r1_edge(\"copy\",src,dst);\n            eng_snap_channels_mark_copy(src,dst,1);")
r1_hook(vk_source "vkCmdDraw(s_cmd, 3, 1, 0, 0);\n    render_end();"
    "vkCmdDraw(s_cmd, 3, 1, 0, 0);\n    r1_edge(\"helper\",src,dst);\n    render_end();")
r1_hook(vk_source "vkCmdClearAttachments(s_cmd, 1, &ca, 1, &rc);"
    "vkCmdClearAttachments(s_cmd, 1, &ca, 1, &rc);
                if (ca.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT) r1_note(\"clear\",r->rt[0],0,0);
                else r1_note(\"clear-ds\",r->depth,r->clear_flags,0);")
r1_hook(vk_source "vkCmdClearColorImage(s_cmd, o->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rg);"
    "vkCmdClearColorImage(s_cmd, o->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rg);
            r1_note(\"clear\",r1_id(o),0,0);")
r1_hook(vk_source "vkCmdClearDepthStencilImage(s_cmd, z->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &dv, 1, &rg);"
    "vkCmdClearDepthStencilImage(s_cmd, z->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &dv, 1, &rg);
            r1_note(\"clear-ds\",r1_id(z),r->clear_flags,0);")
r1_hook(vk_source "eng_encode_records();" "eng_encode_records();\n    if (present_surface) r1_sample(\"present\",eng_owner(present_surface),1);")
r1_hook(vk_source "if (wait || (present_surface && s_headless)) fence_wait(f);"
    "if (r1_active && (sr != VK_SUCCESS || s_dropped)) r1_failed = 1;\n    if (wait || (present_surface && s_headless)) fence_wait(f);")
r1_hook(vk_source "if (s_dropped) {" "if (present_surface && s_headless && r1_active) r1_finish(f,sr,present_surface);\n    if (s_dropped) {")
r1_hook(vk_source "rename(grab_tmp, grab_out);" "if (!rename(grab_tmp, grab_out)) r1_arm();")
r1_hook(vk_source "if (s_rb_buf) vkDestroyBuffer(s_dev, s_rb_buf, NULL);"
    "if (r1_buf) { vkDestroyBuffer(s_dev,r1_buf,NULL); r1_buf = VK_NULL_HANDLE; }\n        if (s_rb_buf) vkDestroyBuffer(s_dev, s_rb_buf, NULL);")
