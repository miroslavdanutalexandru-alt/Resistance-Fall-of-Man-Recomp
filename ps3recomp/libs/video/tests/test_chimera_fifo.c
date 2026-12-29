/* CPU only, from ps3recomp in a VS developer shell:
 * cl /std:c11 /Iinclude /Ilibs\video libs\video\tests\test_chimera_fifo.c libs\video\rsx_commands.c
 * .\test_chimera_fifo.exe
 * Production opt-in: R1_CHIMERA_FIFO=1 with the quick walker enabled.
 */
#include "rsx_commands.h"
#include "rsx_featcov.h"
#include "r1_continuation_slice.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u8* vm_base;
u32 ppu_hle_inject_base;
char* rsx_getenv(const char* key) { return getenv(key); }
void vm_write32(u32 addr, u32 value) { (void)addr; (void)value; abort(); }
static unsigned markers, callbacks;
static const char* expected_marker = "rsx:draw_indexed";
void ps3_ms(const char* key)
{
    if (strcmp(key, expected_marker) || markers != callbacks) abort();
    ++markers;
}
u32 gcm_io_offset_to_ea(u32 io) { (void)io; abort(); }
u32 cellGcmResolveLocated(int local, u32 off) { (void)local; (void)off; abort(); }
unsigned long long ps3_ms_now(void) { abort(); }
void rsx_backend_flush_reads(void) { abort(); }

/* Leave every flag unset so even duplicate writes must be observed. */
unsigned char g_rsx_featcov_flags[RSX_FC_NREGS];
unsigned int g_rsx_featcov_last[RSX_FC_NREGS], g_rsx_featcov_vp_seen[2];
#ifdef R1_FIFO_OBSERVER
static u8* vp_source;
#endif
void rsx_featcov_vp_slow(int p, unsigned v, unsigned s)
{
    (void)p; (void)v; (void)s;
#ifdef R1_FIFO_OBSERVER
    if (vp_source) {
        /* Word zero is consumed; word one is about to be stored. */
        vp_source[0] = 0;
        vp_source[4] = 0x91;
        vp_source[8] = 0xab;
        vp_source = NULL;
        return;
    }
#endif
    abort();
}
int rsx_featcov_fp_program(unsigned key) { (void)key; abort(); }
void rsx_featcov_fp_ucode(int p, const unsigned char* b, unsigned n)
{ (void)p; (void)b; (void)n; abort(); }

static rsx_state scalar, packet, cached;
static rsx_packet_cache cache;
static u32 salt;
static u32 trace[2047][2], seen;
static int comparing;
void rsx_featcov_slow(int port, unsigned idx, unsigned value)
{
    if (port != RSX_FC_PORT_R1 || seen >= 2047) abort();
    if (comparing) {
        if (trace[seen][0] != idx || trace[seen][1] != value) abort();
    } else {
        trace[seen][0] = idx;
        trace[seen][1] = value;
    }
    ++seen;
}

static int check(u32 method, u32 count, int eligible)
{
    u8 bytes[1 + 128 * 4];
    seen = 0;
    comparing = 0;
    if (eligible) {
        for (u32 i = 0; i < count; ++i) {
            u32 v = (0x81230004u + i * 0x12345679u) ^ salt;
            for (u32 j = 0; j < 4; ++j)
                bytes[1 + i * 4 + j] = (u8)(v >> (24 - 8 * j));
            if (rsx_process_method(&scalar, method + 4 * i, v)) return 0;
        }
        if (seen != count) return 0;
    }
    seen = 0;
    comparing = 1;
    int accepted = rsx_try_state_packet(&packet, method, eligible ? bytes + 1 : NULL, count);
    if (accepted != eligible || seen != (eligible ? count : 0) ||
        memcmp(&packet, &scalar, sizeof scalar)) return 0;
    seen = 0;
    accepted = rsx_try_cached_state_packet(&cache, &cached, method, eligible ? bytes + 1 : NULL, count);
    return accepted == eligible && seen == (eligible ? count : 0) &&
           memcmp(&cached, &scalar, sizeof scalar) == 0;
}

static int check_quick_runs(void)
{
    static const u32 hooks[] = {0x50, 0x64, 0x68, 0x6c, 0x1a8, 0x1800, 0x1d70, 0x1d74};
    for (unsigned i = 0; i < sizeof hooks / sizeof hooks[0]; ++i) {
        if (rsx_try_quick_run(&packet, hooks[i], NULL, 3, 0) ||
            rsx_try_quick_run(&packet, hooks[i] - 8, NULL, 3, 1) ||
            rsx_try_quick_run(&packet, hooks[i] - 4, NULL, 3, 1)) return 0;
    }
    if (rsx_try_quick_run(&packet, 0x1ffc, NULL, 2, 1) ||
        rsx_try_quick_run(&packet, 0x1a00, NULL, UINT32_MAX, 1)) return 0;
    u8 bytes[] = {0, 0x81, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    for (int inc = 0; inc <= 1; ++inc) {
        seen = comparing = 0;
        rsx_process_method(&scalar, 0x1a00, 0x81020304);
        rsx_process_method(&scalar, 0x1a00 + inc * 4, 0x05060708);
        rsx_process_method(&scalar, 0x1a00 + inc * 8, 0x090a0b0c);
        if (seen != 3) return 0;
        comparing = 1;
        seen = 0;
        if (!rsx_try_quick_run(&packet, 0x1a00, bytes + 1, 3, inc) ||
            seen != 3 || memcmp(&packet, &scalar, sizeof scalar)) return 0;
    }
    return 1;
}

static u8* pending;
static rsx_backend replacement;
static void next_draw(void* data, u32 primitive, u32 first, u32 count)
{
    if (data != &replacement || markers != 2 || seen != 2 || callbacks != 1 ||
        primitive != 6 || first != 42 || count != 1) abort();
    ++callbacks;
}

static void draw(void* data, u32 primitive, u32 first, u32 count)
{
    rsx_state* state = data;
    if (markers != callbacks + 1 || seen != markers) abort();
    if (!callbacks) {
        if (primitive != 5 || first != 0xffffff || count != 256) abort();
        pending[4] = 0;
        pending[7] = 42;
        state->primitive_type = 6;
        ++state->prim_break;
        rsx_set_backend(&replacement);
    } else abort();
    ++callbacks;
}

static int check_index_packet(void)
{
    rsx_backend backend = {0};
    backend.draw_indexed = draw;
    replacement.draw_indexed = next_draw;
    replacement.userdata = &replacement;
    seen = comparing = 0;
    if (rsx_try_index_packet(&packet, 0x1824, NULL, 2, 2)) return 0;
    for (unsigned mode = 0; mode < 2; ++mode) {
        u8 payload[] = {0, 255,255,255,255, 255,0,0,1};
        pending = payload + 1;
        rsx_state* st = mode ? &packet : &scalar;
        st->primitive_type = 5;
        backend.userdata = st;
        rsx_set_backend(&backend);
        markers = callbacks = seen = 0;
        comparing = mode;
        if (rsx_try_index_packet(st, 0x1824, pending, 2, 0) ||
            rsx_try_index_packet(st, 0x1824, pending, 1, 2) ||
            rsx_try_index_packet(st, 0x1824, pending, 2048, 2) ||
            rsx_try_index_packet(st, 0x1800, pending, 2, 2) || seen || callbacks) return 0;
        int accepted = mode && rsx_try_index_packet(st, 0x1824, pending, 2, 2);
        const char* chain = getenv("RSX_METHOD_CHAIN");
        if (mode && accepted != !(chain && atoi(chain))) return 0;
        if (!accepted) for (int i = 0; i < 8; i += 4) {
            u32 value = 0;
            for (int j = 0; j < 4; ++j) value = (value << 8) | pending[i+j];
            if (rsx_process_method(st, NV4097_DRAW_INDEX_ARRAY, value)) return 0;
        }
        if (seen != 2 || markers != 2 || callbacks != 2 || rsx_get_backend() != &replacement) return 0;
    }
    rsx_set_backend(NULL);
    return !memcmp(&scalar, &packet, sizeof scalar);
}

static void captured_draw(void* data, u32 primitive, u32 first, u32 count)
{
    const R1Slice* s = (const R1Slice*)data + callbacks;
    if (markers != callbacks + 1 || seen != markers || primitive != s->primitive ||
        first != s->event.first || count != s->count) abort();
    ++callbacks;
}

/* The slice records callback arguments, not FIFO headers or mapping boundaries. */
static int replay(const char* path)
{
    static R1Slice slices[R1_SLICE_LIMIT];
    R1SliceHeader h;
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    int ok = fread(&h, sizeof h, 1, f) == 1 && h.version == R1_SLICE_VERSION &&
             h.stride == sizeof *slices && h.count && h.count <= R1_SLICE_LIMIT &&
             fread(slices, sizeof *slices, h.count, f) == h.count && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok) return 0;
    rsx_backend backend = {0};
    backend.draw_indexed = captured_draw;
    rsx_set_backend(&backend);
    unsigned hits = 0, words = 0;
    const char* chain = getenv("RSX_METHOD_CHAIN");
    for (unsigned i = 0; i < h.count;) {
        R1Slice* group = slices + i;
        R1Word start = group->event.draw.word;
        unsigned n = 1;
        while (start.packet && start.noninc && i + n < h.count && n < 2047) {
            R1Word next = group[n].event.draw.word;
            if (next.packet != start.packet || !next.noninc || next.ordinal != start.ordinal + n ||
                group[n].primitive != group->primitive) break;
            ++n;
        }
        backend.userdata = group;
        scalar.primitive_type = packet.primitive_type = group->primitive;
        u8 be[2047 * 4];
        comparing = markers = callbacks = seen = 0;
        for (unsigned j = 0; j < n; ++j) {
            if (!group[j].count || group[j].count > 256 || group[j].event.first > 0xffffff) return 0;
            u32 v = ((group[j].count - 1) << 24) | group[j].event.first;
            for (unsigned k = 0; k < 4; ++k) be[j * 4 + k] = (u8)(v >> (24 - 8 * k));
            if (rsx_process_method(&scalar, NV4097_DRAW_INDEX_ARRAY, v)) return 0;
        }
        if (callbacks != n) return 0;
        comparing = 1;
        markers = callbacks = seen = 0;
        int accepted = rsx_try_index_packet(&packet, NV4097_DRAW_INDEX_ARRAY, be, n, start.noninc ? 2 : 0);
        if (accepted != (n > 1 && !(chain && atoi(chain)))) return 0;
        if (accepted) {
            ++hits;
            words += n;
        } else {
            for (unsigned j = 0; j < n; ++j)
                if (rsx_process_method(&packet, NV4097_DRAW_INDEX_ARRAY, trace[j][1])) return 0;
        }
        if (callbacks != n || seen != n || markers != n) return 0;
        i += n;
    }
    rsx_set_backend(NULL);
    printf("replay: %u callbacks, %u direct groups, %u direct words\n", h.count, hits, words);
    return !memcmp(&scalar, &packet, sizeof scalar);
}

#ifdef R1_FIFO_OBSERVER
static void observe_draw(void* data, u32 primitive, u32 first, u32 count)
{
    u32* args = data;
    if (primitive != args[0] || first != (args[1] & 0xffffffu) ||
        count != (args[1] >> 24) + 1 || markers != callbacks + 1) abort();
    args[0] = args[1] = 0;
    args[2] = 0;
    ++callbacks;
}

static int check_draw_consumption(void)
{
    r1_fifo_trace t = {0};
    for (unsigned indexed = 0; indexed < 2; ++indexed) {
        const u32 headers[] = {R1_BEGIN_END, indexed ? R1_DRAW_INDEX : R1_DRAW_ARRAYS, R1_BEGIN_END};
        const u32 primitive = indexed ? 5 : 8;
        const u32 draw = indexed ? 0xff00002au : 0x67000000u;
        u32 args[] = {primitive, draw, 9};
        rsx_backend backend = {0};
        backend.userdata = args;
        if (indexed) backend.draw_indexed = observe_draw;
        else backend.draw_arrays = observe_draw;
        expected_marker = indexed ? "rsx:draw_indexed" : "rsx:draw_arrays";
        rsx_state_init(&packet);
        rsx_set_backend(&backend);
        markers = callbacks = seen = 0;
        r1_fifo_begin(&t, 0, 24);
        for (u32 i = 0; i < 3; ++i) {
            const u32 v = args[i];
            r1_fifo_note(&t, 8 * i, headers[i]);
            r1_fifo_draw_word(&t, t.sequence, i, 8 * i, headers[i], v, packet.in_begin_end);
            if (i < 2 && (t.records[0].payload_valid || t.records[i].payload_valid)) return 1;
            if (rsx_process_method(&packet, headers[i] & 0x1ffcu, v)) return 2;
        }
        rsx_set_backend(NULL);
        r1_fifo_finish(&t, 24);
        if (callbacks != 1 || markers != 1 || packet.in_begin_end || !r1_fifo_contiguous(&t) ||
            !t.records[0].payload_valid || !t.records[1].payload_valid || !t.records[2].payload_valid ||
            t.records[0].payload != primitive || t.records[1].payload != draw || t.records[2].payload) return 3;
    }
    puts("PASS: native BEGIN/DRAW/END, arrays 104, indexed first 42 count 256, callback mutation");
    return 0;
}

static int check_vp_consumption(void)
{
    r1_fifo_trace t = {0};
    for (unsigned mode = 0; mode < 3; ++mode) {
        const u32 h = (4u << 18) | 0xb80u | (mode == 1 ? 0x40000000u : 0);
        const u32 start = mode == 2 ? (u32)sizeof packet.vp_ucode - 8 : 0;
        const u32 consumed = mode == 2 ? 2 : 4;
        u8 bytes[16] = {0x81, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        memset(&packet, 0, sizeof packet);
        packet.vp_ucode_write = start;
        r1_fifo_begin(&t, 0, 20);
        r1_fifo_note(&t, 0, h);
        vp_source = bytes;
        r1_fifo_consume_vp(&packet, bytes, 4, &t, t.sequence, 0, 0, h);
        r1_fifo_finish(&t, 20);
        const u32 expected[] = {0x81020304u, 0x91060708u, 0xab0a0b0cu, 0x0d0e0f10u};
        if (!r1_fifo_contiguous(&t) || packet.vp_ucode_gen != consumed ||
            packet.vp_ucode_write != start + consumed * 4 ||
            packet.vp_ucode_bytes != packet.vp_ucode_write || !packet.vp_dirty) return 1;
        if (mode == 2) {
            /* The final two words occupy lanes 2 and 3, without a D1 callback. */
            const u32 tail[] = {0x81020304u, 0x05060708u};
            if (memcmp(packet.vp_ucode + start, tail, sizeof tail)) return 2;
        } else if (vp_source || memcmp(packet.vp_ucode, expected, sizeof expected)) return 3;
        vp_source = NULL;
        if (mode == 0) {
            if (t.vp[0].count != 4 || memcmp(t.vp[0].words, expected, sizeof expected)) return 4;
        } else if (t.vp[0].count) return 5;
    }
    puts("PASS: native VP consumption, callback mutation, NI and cursor truncation");
    return 0;
}
#endif

int main(int argc, char** argv)
{
#ifdef R1_FIFO_OBSERVER
    if (argc == 2 && !strcmp(argv[1], "--vp-consumption")) return check_vp_consumption();
    if (argc == 2 && !strcmp(argv[1], "--draw-consumption")) return check_draw_consumption();
#endif
    static const u32 banks[][2] = {
        {0x0900, 32}, {0x1680, 16}, {0x1740, 16}, {0x1840, 16}, {0x1A00, 128}
    };
    static const u32 excluded[] = {
        0, 0x50, 0x64, 0x68, 0x6C, 0x104, 0x1A8, 0x30C, 0x1800, 0x1808,
        0x1814, 0x1824, 0x1D6C, 0x1D70, 0x1D74, 0x1D94, 0x1FD8, 0xEB00
    };
    rsx_state_init(&scalar);
    scalar.in_begin_end = 1;
    memcpy(&packet, &scalar, sizeof scalar);
    memcpy(&cached, &scalar, sizeof scalar);
    for (unsigned i = 0; i < sizeof banks / sizeof banks[0]; ++i) {
        u32 start = banks[i][0], n = banks[i][1];
        if (!check(start, n, 1)) return 1;
        salt ^= 0x55aa55aau;
        const u64 hits = cache.hits;
        if (!check(start, n, 1) || cache.hits != hits + 1) return 1;
        if (!check(start, n, 1) || !check(start + 4, n - 1, 1) ||
            !check(start - 4, 2, 0) || !check(start, n + 1, 0) ||
            !check(start + 1, 2, 0) || !check(start, 0, 0) ||
            !check(start, 1, 0) || !check(start, 0x40000002u, 0)) {
            fprintf(stderr, "FIFO mismatch at bank 0x%04X\n", start);
            return 1;
        }
    }
    for (unsigned i = 0; i < sizeof excluded / sizeof excluded[0]; ++i)
        if (!check(excluded[i], 2, 0)) return 1;
    if (!check(0x1A00, 2, 1) || !check(0x1A00, 66, 1) ||
        !check(0x1A00, 130, 0) || !check(0x1A00, 2, 1)) return 1;
    if (!check_quick_runs()) return 1;
    if (!check_index_packet()) return 1;
    if (argc == 2 && !replay(argv[1])) return 1;
    puts("test_chimera_fifo: PASS");
    return 0;
}
