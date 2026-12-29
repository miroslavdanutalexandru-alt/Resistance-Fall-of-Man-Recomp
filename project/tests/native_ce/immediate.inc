// ATTR0 completion advances the push stream even without a DRAW_ARRAYS packet.
static void r1_push_position(const rsx_dispatch* r)
{
    ++dc.n_packets;
    if (!dc.fetch_ok) return;
    if (dc.n_immediate >= 4096u) {
        dc.fetch_ok = 0;
        return;
    }
    if (dc.cap_immediate <= dc.n_immediate) {
        const u32 capacity = dc.cap_immediate ? 2 * dc.cap_immediate : 64;
        void* storage = realloc(dc.immediate, sizeof(*dc.immediate) * capacity);
        if (!storage) {
            dc.fetch_ok = 0;
            return;
        }
        dc.immediate = storage;
        dc.cap_immediate = capacity;
    }
    const u32 vertex = dc.n_immediate++;
    for (u32 slot = 0; slot < RSX_DSP_NUM_VERTEX_ATTR; ++slot) {
        const u32 word = 0x1c00 / 4 + 4 * slot;
        float* dst = dc.immediate[vertex][slot];
        if (r->seen[word] || r->seen[word+1] || r->seen[word+2] || r->seen[word+3])
            memcpy(dst, r->regs + word, sizeof(dc.immediate[vertex][slot]));
        else
            rsx_dsp_vertex_default(r, slot, dst);
    }
}

// CE folds packed writes into DATA4F but only tracks ATTR3. Preserve explicit
// zeroes for the snapshot without changing the ordinary array fetch path.
static void r1_register_vertex(rsx_dispatch* r, u32 m)
{
    u32 attr;
    if (m >= 0x1c00 && m < 0x1d00) attr = (m - 0x1c00) >> 4;
    else if (m >= 0x1500 && m < 0x1600) attr = (m - 0x1500) >> 4;
    else if (m >= 0x1880 && m < 0x1900) attr = (m - 0x1880) >> 3;
    else if (m >= 0x1900 && m < 0x1980) attr = (m & 0x3f) >> 2;
    else if (m >= 0x1980 && m < 0x1a00) attr = (m - 0x1980) >> 3;
    else if (m >= 0x0a80 && m < 0x0b00) attr = (m - 0x0a80) >> 3;
    else if (m >= 0x1e40 && m < 0x1e80) attr = (m - 0x1e40) >> 2;
    else return;
    if (attr != 3) r->seen[(0x1c00 + attr * 16) >> 2] = 1;
    if (!r->in_begin_end || attr) return;
    switch (m) {
    case 0x1884: case 0x1508: case 0x1c0c: case 0x1e40:
    case 0x1900: case 0x1940: case 0x1984: case 0x0a84:
        if (!dc.n_immediate) dc.immediate_method = m;
        r1_push_position(r);
        break;
    }
}
