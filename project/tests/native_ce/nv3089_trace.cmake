# Observe the branches actually taken. Do not invoke another renderer or drain pending records.
string(FIND "${patched}" "static void nv3089_blit(void)" start_nv)
string(FIND "${patched}" "/* NV0039 memory-to-memory copy" end_nv)
if(start_nv LESS 0 OR end_nv LESS_EQUAL start_nv)
    message(FATAL_ERROR "NV3089 implementation moved")
endif()
math(EXPR length_nv "${end_nv}-${start_nv}")
string(SUBSTRING "${patched}" ${start_nv} ${length_nv} nv)
string(SUBSTRING "${patched}" 0 ${start_nv} before_nv)
string(SUBSTRING "${patched}" ${end_nv} -1 after_nv)
r1_hook(nv "static void nv3089_blit(void)" "static void r1_blit_body(u32* route)")
r1_hook(nv "copy_backend->surface_copy(s_nv3089.in_off" "*route |= 1u, copy_backend->surface_copy(s_nv3089.in_off")
r1_hook(nv "rsx_live_draw_blit(sl ?" "*route |= 2u;\n        rsx_live_draw_blit(sl ?")
r1_hook(nv "if (!rok &&" "*route |= rok ? 4u : 8u;\n        if (!rok &&")
r1_hook(nv "rsx_live_draw_note_resolve(sl," "*route |= 16u, rsx_live_draw_note_resolve(sl,")
r1_hook(nv "if (stiled && !trow) return;" "if (stiled && !trow) return;\n        *route |= 32u;")
r1_hook(nv "static int _w = 0;" "*route |= 64u;\n        static int _w = 0;")
r1_hook(nv "if (!srow) return;" "if (!srow) return;\n        *route |= 128u;")
r1_hook(nv "/* the source start in whole texels:" "*route |= 256u;\n        /* the source start in whole texels:")
r1_hook(nv "if (cap < 0) { const char* e = getenv(\"NV3089_DBG\");"
    "*route |= 512u;\n      if (cap < 0) { const char* e = getenv(\"NV3089_DBG\");")
set(patched "${before_nv}${nv}
static void nv3089_blit(void)
{
    extern int r1_nv_active(void);
    extern void r1_nv_observe(const u32*);
    u32 route = 0;
    r1_blit_body(&route);
    if (!r1_nv_active()) return;
    const u32 fields[] = {
        s_nv3089.in_off, s_gcm2d.dst_offset, route,
        s_nv3089.src_dma, s_gcm2d.dst_dma, s_nv309e.active,
        s_nv3089.in_fmt, s_gcm2d.pitch >> 16, s_gcm2d.color_fmt,
        s_nv3089.in_sz, s_nv3089.out_sz, s_nv3089.fmt,
        s_nv3089.ds_dx, s_nv3089.dt_dy, s_nv3089.in_uv,
        s_nv3089.out_pt, s_nv3089.clip_pt, s_nv3089.clip_sz
    };
    r1_nv_observe(fields);
}
${after_nv}")
string(APPEND engine "
void r1_nv_observe(const u32* fields)
{
    extern void r1_nv_record(const u32*,u32,u32,u32);
    u32 handles[2] = {0}, displays = 0;
    for (u32 side = 0; side < 2; ++side) {
        const u32 loc = fields[3 + side] == 0xfeed0001u;
        for (u32 i = 0; i < g.n_surfaces; ++i) {
            const eng_surface* s = &g.surfaces[i];
            if (s->handle && s->location == loc && s->offset == fields[side])
                handles[side] = handles[side] ? ~0u : s->handle;
        }
        if (side) for (u32 i = 0; i < 8; ++i) {
            const eng_display_buffer* d = &g.display_buffers[i];
            if (d->valid && d->location == loc && d->offset == fields[1]) displays |= 1u << i;
        }
    }
    r1_nv_record(fields,handles[0],handles[1],displays);
}
")
