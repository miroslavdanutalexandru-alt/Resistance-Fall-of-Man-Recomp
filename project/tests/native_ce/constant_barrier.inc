// RPCS3 #10754: earlier packets must consume the constants in effect when
// issued. CE queues ranges until END, so finish a complete list before mutation.
static void r1_constant_barrier(rsx_dispatch* r, u32 method, u32 count, const u8* be, u32 arg)
{
    if (!r->in_begin_end || !dc.n_packets || method < 0x1F00u || method >= 0x1F80u ||
        !count || count > (0x1F80u - method) / 4 || r->inline_len || dc.inl ||
        !r->sink.end || !r->sink.begin || (dc.n_idx && dc.n_arr)) return;
    const u32 load = r->regs[0x1EFC >> 2];
    if (load >= RSX_DSP_NUM_CONSTANTS) return;
    const u32 first = load * 4 + (method - 0x1F00u) / 4;
    for (u32 i = 0; i < count && first + i < RSX_DSP_NUM_CONSTANTS * 4; ++i) {
        u32 value = arg;
        if (be) {
            memcpy(&value, be + 4 * i, 4);
            value = ps3_bswap32(value);
        }
        if (r->constants[(first + i) / 4][(first + i) % 4] == value) continue;

        // Splitting a strip or an incomplete primitive would lose connectivity.
        u32 width;
        switch (r->current_primitive) {
        case RSX_PRIMITIVE_POINTS: width = 1; break;
        case RSX_PRIMITIVE_LINES: width = 2; break;
        case RSX_PRIMITIVE_TRIANGLES: width = 3; break;
        case RSX_PRIMITIVE_QUADS: width = 4; break;
        default: return;
        }
        if (dc.n_idx) {
            rsx_dsp_index_array ia;
            rsx_dsp_get_index_array(r, &ia);
            if (rsx_dsp_restart_index_enabled(r, ia.is_u32)) return;
        }
        for (u32 k = 0; k < dc.n_idx; ++k) if (dc.idx[k].count % width) return;
        for (u32 k = 0; k < dc.n_arr; ++k) if (dc.arr[k].count % width) return;
        r->sink.end(r->sink.user, r);
        r->sink.begin(r->sink.user, r, r->current_primitive);
        return;
    }
}

static void r1_dispatch_method(rsx_dispatch* r, u32 method, u32 arg)
{
    r1_constant_barrier(r, method, 1, NULL, arg);
    rsx_dispatch_method(r, method, arg);
}

static int r1_dispatch_upload_run(rsx_dispatch* r, u32 method, u32 count, const u8* be)
{
    r1_constant_barrier(r, method, count, be, 0);
    return rsx_dispatch_upload_run(r, method, count, be);
}
