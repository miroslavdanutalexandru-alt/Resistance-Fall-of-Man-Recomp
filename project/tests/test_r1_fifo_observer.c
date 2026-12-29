#include "r1_fifo_observer.h"
#include "rsx_commands.h"
#include <stdio.h>
#include <string.h>

static u8 arguments[] = {0xff, 0x33, 0x66, 0x99, 0, 0, 0, 0xf3};
static unsigned dispatched;
static u8* surface_source;
static u8* index_source;
static u32 consumed[5];

int rsx_process_method(rsx_state* state, u32 method, u32 data)
{
    (void)state;
    if (index_source && dispatched < 2 && method == 0x181cu + 4u * dispatched) {
        consumed[dispatched] = data;
        index_source[4 * dispatched] = 0xff;
        if (!dispatched) index_source[7] = 0x11;
        ++dispatched;
        return 0;
    }
    if (surface_source && dispatched < 5 && method == 0x200u + 4u * dispatched) {
        consumed[dispatched] = data;
        surface_source[4 * dispatched] = 0xff;
        if (dispatched == 0) surface_source[15] = 0x80;
        ++dispatched;
        return 0;
    }
    if (!dispatched && method == 0x1d90u && data == 0xff336699u) {
        /* A callback can change both the consumed and the not-yet-read word. */
        arguments[0] = 0;
        arguments[7] = 0x50;
        dispatched = 1;
    } else if (dispatched == 1 && method == 0x1d94u && data == 0x50u) {
        arguments[7] = 0;
        dispatched = 2;
    } else {
        dispatched = 3;
    }
    return 0;
}

int main(void)
{
    r1_fifo_trace t = {0};
    const uint32_t single = (1u << 18) | 0x1808;
    if (r1_fifo_contiguous(&t)) return 1;
    r1_fifo_begin(&t, 0xffff8, 0x10000c);
    r1_fifo_note(&t, 0xffff8, (2u << 18) | 0x200);
    r1_fifo_note(&t, 0x100004, single | 0x40000000u);
    r1_fifo_finish(&t, 0x10000c);
    if (!r1_fifo_contiguous(&t) || t.count != 2 || t.records[1].io != 0x100004 ||
        t.records[1].word != (single | 0x40000000u)) return 2;
    const uint64_t previous = t.sequence;
    r1_fifo_begin(&t, 0, 24);
    r1_fifo_note(&t, 0, single);
    r1_fifo_note(&t, 16, single);
    r1_fifo_finish(&t, 24);
    if (!t.gap || r1_fifo_contiguous(&t) || t.sequence == previous) return 3;
    r1_fifo_begin(&t, 0, 8);
    r1_fifo_note(&t, 0, single);
    r1_fifo_note(&t, 0, single);
    if (!t.gap || t.count != 2 || r1_fifo_contiguous(&t)) return 4;
    r1_fifo_begin(&t, 0, 8);
    r1_fifo_note(&t, 0, single);
    r1_fifo_finish(&t, 4);
    if (r1_fifo_contiguous(&t)) return 5;
    r1_fifo_begin(&t, 0xfffffffcu, 4);
    r1_fifo_note(&t, 0xfffffffcu, single);
    if (!t.gap) return 6;
    r1_fifo_begin(&t, 0, 8);
    r1_fifo_note(&t, 0, single | 0x20000000u);
    if (!t.gap) return 7;
    r1_fifo_begin(&t, 0, 8 * R1_FIFO_CAPACITY);
    for (unsigned i = 0; i < R1_FIFO_CAPACITY; ++i) r1_fifo_note(&t, 8 * i, single);
    if (!r1_fifo_contiguous(&t)) return 8;
    r1_fifo_note(&t, t.put, 0);
    if (!t.overflow || r1_fifo_contiguous(&t) || t.count != R1_FIFO_CAPACITY ||
        t.records[0].word != single || t.records[t.count - 1].io != t.put - 8) return 9;
    r1_fifo_begin(&t, 0, 8);
    r1_fifo_note(&t, 0, single);
    r1_fifo_finish(&t, 8);
    if (!r1_fifo_contiguous(&t) || t.count != 1) return 10;
    puts("PASS: split page, gap, revisit, stalled cursor, wrap, branch, capacity, overflow and reset");

    const uint32_t mask = (1u << 18) | 0x324u, ni = mask | 0x40000000u;
    uint32_t source = 0x01000100u;
    r1_fifo_begin(&t, 0, 16);
    r1_fifo_note(&t, 0, single);
    r1_fifo_note(&t, 8, mask);
    if (r1_fifo_scalar(&t, t.sequence, 0, 8, mask, source) ||
        r1_fifo_scalar(&t, t.sequence, 1, 4, mask, source) ||
        r1_fifo_scalar(&t, t.sequence, 1, 8, ni, source) ||
        !r1_fifo_scalar(&t, t.sequence, 1, 8, mask, source)) return 11;
    source = 0;
    r1_fifo_finish(&t, 16);
    if (r1_fifo_scalar(&t, t.sequence, 1, 8, mask, source) ||
        !t.records[1].payload_valid || t.records[1].payload != 0x01000100u ||
        t.records[0].payload_valid) return 12;

    const uint64_t old = t.sequence;
    r1_fifo_begin(&t, 0, 16);
    r1_fifo_note(&t, 0, ni);
    r1_fifo_note(&t, 8, mask);
    if (t.records[1].payload_valid || t.records[1].payload ||
        r1_fifo_scalar(&t, old, 1, 8, mask, source) ||
        r1_fifo_scalar(&t, t.sequence, 0, 0, ni, source)) return 13;
    r1_fifo_begin(&t, 0, 8);
    r1_fifo_note(&t, 0, ni);
    if (!r1_fifo_scalar(&t, t.sequence, 0, 0, ni, 0) ||
        !t.records[0].payload_valid || t.records[0].payload) return 14;
    r1_fifo_note(&t, 0, ni);
    if (r1_fifo_scalar(&t, t.sequence, 1, 0, ni, 1)) return 15;
    r1_fifo_finish(&t, 8);
    if (t.records[0].payload_valid || t.records[1].payload_valid) return 16;

    const uint32_t color = (1u << 18) | 0x1d90u, clear = (1u << 18) | 0x1d94u;
    const uint32_t excluded[] = {single, mask | 0x2000u, mask | 0x20000000u,
                                 (2u << 18) | 0x324u, (1u << 18) | 0x1d70u,
                                 color | 0x2000u, clear | 0x2000u, (1u << 18) | 0x1d8cu,
                                 (2u << 18) | 0x1d90u, (2u << 18) | 0x1d94u};
    for (unsigned i = 0; i < sizeof excluded / sizeof excluded[0]; ++i) {
        r1_fifo_begin(&t, 0, 16);
        r1_fifo_note(&t, 0, excluded[i]);
        if (r1_fifo_scalar(&t, t.sequence, 0, 0, excluded[i], 1) ||
            t.records[0].payload_valid) return 17;
    }
    r1_fifo_begin(&t, 0, 8 * (R1_FIFO_CAPACITY + 1));
    for (unsigned i = 0; i < R1_FIFO_CAPACITY; ++i) r1_fifo_note(&t, 8 * i, mask);
    r1_fifo_note(&t, 8 * R1_FIFO_CAPACITY, mask);
    if (r1_fifo_scalar(&t, t.sequence, R1_FIFO_CAPACITY, 8 * R1_FIFO_CAPACITY, mask, 1) ||
        r1_fifo_scalar(&t, t.sequence, R1_FIFO_CAPACITY - 1, 8 * (R1_FIFO_CAPACITY - 1), mask, 1) ||
        t.records[R1_FIFO_CAPACITY - 1].payload_valid) return 18;
    puts("PASS: owned 0324 scalar, exact correlation, exclusions and stale slot rejection");
    const uint32_t requests[] = {0xf3u, 1u, 0x50u, 0u};
    for (unsigned i = 0; i < sizeof requests / sizeof requests[0]; ++i) {
        const uint32_t mode = (i & 1u) << 30;
        r1_fifo_begin(&t, 0, 16);
        r1_fifo_note(&t, 0, color | mode);
        if (r1_fifo_scalar(&t, t.sequence, 0, 0, clear | mode, requests[i]) ||
            !r1_fifo_scalar(&t, t.sequence, 0, 0, color | mode, 0xff336699u)) return 19;
        r1_fifo_note(&t, 8, clear | mode);
        if (r1_fifo_scalar(&t, t.sequence, 1, 8, color | mode, 0xff336699u) ||
            !r1_fifo_scalar(&t, t.sequence, 1, 8, clear | mode, requests[i])) return 20;
        r1_fifo_finish(&t, 16);
        if (!r1_fifo_contiguous(&t) || !t.records[0].payload_valid || !t.records[1].payload_valid ||
            t.records[0].payload != 0xff336699u || t.records[1].payload != requests[i]) return 21;
    }
    puts("PASS: separate 1D90/1D94 scalars, full/depth/partial/zero, swapped headers rejected");
    r1_fifo_pair pair = {0};
    r1_fifo_begin(&t, 0, 12);
    r1_fifo_note(&t, 0, R1_CLEAR_PAIR);
    if (!rsx_try_quick_run_observed(NULL, 0x1d90, arguments, 2, 1, &pair, NULL) || dispatched != 2 ||
        !r1_fifo_commit_pair(&t, t.sequence, 0, 0, &pair) ||
        r1_fifo_commit_pair(&t, t.sequence, 0, 0, &pair)) return 22;
    r1_fifo_finish(&t, 12);
    if (!t.records[0].payload_valid || t.records[0].payload != 0xff336699u ||
        t.records[0].second_payload != 0x50u) return 23;
    const uint64_t first_walk = t.sequence;
    r1_fifo_begin(&t, 0, 12);
    r1_fifo_note(&t, 0, R1_CLEAR_PAIR);
    if (t.records[0].payload_valid || t.records[0].second_payload ||
        r1_fifo_commit_pair(&t, first_walk, 0, 0, &pair) ||
        r1_fifo_commit_pair(&t, t.sequence, 0, 4, &pair)) return 24;
    r1_fifo_pair scalar = {0};
    r1_pair_word(&scalar, 0, 0x1d90, 0);
    if (r1_fifo_commit_pair(&t, t.sequence, 0, 0, &scalar) || t.records[0].payload_valid) return 25;
    r1_pair_word(&scalar, 1, 0x1d94, 0xf3);
    if (!r1_fifo_commit_pair(&t, t.sequence, 0, 0, &scalar) ||
        t.records[0].payload != 0 || t.records[0].second_payload != 0xf3) return 26;
    r1_fifo_finish(&t, 8);
    if (t.records[0].payload_valid) return 27;
    const uint32_t rejected[] = {R1_CLEAR_PAIR | 0x40000000u, R1_CLEAR_PAIR | 0x2000u,
                                 (2u << 18) | 0x1d94u, (3u << 18) | 0x1d90u};
    for (unsigned i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        r1_fifo_begin(&t, 0, 16);
        r1_fifo_note(&t, 0, rejected[i]);
        if (r1_fifo_commit_pair(&t, t.sequence, 0, 0, &pair) || t.records[0].payload_valid) return 28;
    }
    r1_fifo_begin(&t, 0, 12);
    r1_fifo_note(&t, 0, R1_CLEAR_PAIR);
    r1_fifo_pair reversed = {0};
    r1_pair_word(&reversed, 1, 0x1d94, 0xf3);
    r1_pair_word(&reversed, 0, 0x1d90, 0);
    if (r1_fifo_commit_pair(&t, t.sequence, 0, 0, &reversed)) return 29;
    puts("PASS: owned clear pair, callback mutation, scalar order and incomplete/mismatched rejection");
    for (unsigned run = 0; run < 2; ++run) {
        u8 data[] = {0, 9, 0, 0, 0, 0, 0, 1};
        r1_fifo_pair indices = {0};
        index_source = data;
        dispatched = 0;
        r1_fifo_begin(&t, 0, 12);
        r1_fifo_note(&t, 0, R1_INDEX_PAIR);
        if (run) {
            if (!rsx_try_quick_run_observed(NULL, 0x181c, data, 2, 1, &indices, NULL)) return 49;
        } else {
            for (u32 i = 0; i < 2; ++i) {
                const u32 m = 0x181c + 4 * i;
                const u32 v = r1_fifo_decode_word(data + 4 * i, i, m, NULL);
                r1_pair_word(&indices, i, m, v);
                rsx_process_method(NULL, m, v);
            }
        }
        index_source = NULL;
        if (dispatched != 2 || consumed[0] != 0x90000 || consumed[1] != 0x11 ||
            r1_fifo_commit_pair(&t, t.sequence, 0, 0, &pair) ||
            !r1_fifo_commit_pair(&t, t.sequence, 0, 0, &indices) ||
            t.records[0].payload != consumed[0] || t.records[0].second_payload != consumed[1]) return 50;
        r1_fifo_finish(&t, 12);
        if (!t.records[0].payload_valid) return 51;
        const u32 wrong[] = {R1_CLEAR_PAIR, R1_INDEX_PAIR | 0x40000000u, R1_INDEX_PAIR | 0x2000u,
                             R1_INDEX_PAIR + 4, (1u << 18) | 0x181cu};
        for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; ++i) {
            r1_fifo_begin(&t, 0, 12);
            r1_fifo_note(&t, 0, wrong[i]);
            if (r1_fifo_commit_pair(&t, t.sequence, 0, 0, &indices) || t.records[0].payload_valid) return 52;
        }
    }
    puts("PASS: index address/DMA pair, scalar and quick-run mutation, cross-pair rejection");
    const uint32_t setup[] = {0x0194, 0x0200, 0x0204, 0x0208, 0x020c, 0x0210,
                              0x08e4, 0x1d60, 0x1e9c, 0x1ea0, 0x1ff0, 0x1ff4};
    const unsigned fixed = sizeof setup / sizeof setup[0];
    for (unsigned mode = 0; mode < 2; ++mode) {
        r1_fifo_begin(&t, 0, 8 * (fixed + 32));
        for (unsigned i = 0; i < fixed + 32; ++i) {
            const uint32_t method = i < fixed ? setup[i] :
                (i < fixed + 16 ? 0x1680u : 0x1740u) + 4 * ((i - fixed) % 16);
            const uint32_t h = (mode << 30) | (1u << 18) | method;
            r1_fifo_note(&t, 8 * i, h);
            if (r1_fifo_scalar(&t, t.sequence, i, 8 * i, h ^ 0x40000000u, 0) ||
                !r1_fifo_scalar(&t, t.sequence, i, 8 * i, h, 0x80000000u | i)) return 30;
        }
        r1_fifo_finish(&t, t.put);
        if (!r1_fifo_contiguous(&t)) return 31;
        for (unsigned i = 0; i < fixed + 32; ++i)
            if (!t.records[i].payload_valid || t.records[i].payload != (0x80000000u | i)) return 32;
    }
    const uint32_t unsupported[] = {0x0214, 0x0b80, 0x0bfc, 0x167c, 0x1681, 0x16c0,
                                    0x173c, 0x1780, 0x1808, 0x1814, 0x1f00, 0x1f7c,
                                    0x1fd8, 0x1ff8, 0x28e4, 0x11680};
    for (unsigned i = 0; i < sizeof unsupported / sizeof unsupported[0]; ++i) {
        const uint32_t h = (1u << 18) | unsupported[i];
        r1_fifo_begin(&t, 0, 8);
        r1_fifo_note(&t, 0, h);
        if (r1_fifo_scalar(&t, t.sequence, 0, 0, h, 1) || t.records[0].payload_valid) return 33;
    }
    r1_fifo_begin(&t, 0, 12);
    const uint32_t clip_pair = (2u << 18) | 0x0200u;
    r1_fifo_note(&t, 0, clip_pair);
    if (r1_fifo_scalar(&t, t.sequence, 0, 0, clip_pair, 1) || t.records[0].payload_valid) return 34;
    puts("PASS: setup scalars, both vertex banks, NI correlation and excluded packets");
    const uint32_t vp_header = (32u << 18) | 0x0b80u;
    r1_vp_upload upload = {0};
    uint8_t be[] = {0x80, 0x23, 0x45, 0}, dst[4];
    r1_fifo_begin(&t, 0, 132);
    r1_fifo_note(&t, 0, vp_header);
    for (unsigned i = 0; i < 32; ++i) {
        be[3] = (uint8_t)i;
        if (r1_fifo_commit_vp(&t, t.sequence, 0, 0, vp_header, &upload)) return 35;
        r1_fifo_vp_store(dst, be, &upload);
        if (dst[0] != i || dst[1] != 0x45 || dst[2] != 0x23 || dst[3] != 0x80) return 36;
    }
    if (r1_fifo_commit_vp(&t, t.sequence - 1, 0, 0, vp_header, &upload) ||
        r1_fifo_commit_vp(&t, t.sequence, 0, 4, vp_header, &upload) ||
        !r1_fifo_commit_vp(&t, t.sequence, 0, 0, vp_header, &upload) ||
        r1_fifo_commit_vp(&t, t.sequence, 0, 0, vp_header, &upload)) return 37;
    upload.words[0] = 0;
    be[0] = 0;
    if (t.vp[0].count != 32 || t.vp[0].words[0] != 0x80234500u ||
        t.vp[0].words[31] != 0x8023451fu || t.records[0].payload_valid) return 38;
    r1_fifo_finish(&t, 128);
    if (t.vp[0].count) return 39;
    const uint32_t last = (1u << 18) | 0x0bfcu;
    if (!r1_fifo_vp_eligible(last, 1) || r1_fifo_vp_eligible(last | 0x40000000u, 1) ||
        r1_fifo_vp_eligible(last | 0x2000u, 1) || r1_fifo_vp_eligible(last | 1u, 1) ||
        r1_fifo_vp_eligible((2u << 18) | 0x0bfcu, 2) ||
        r1_fifo_vp_eligible((33u << 18) | 0x0b80u, 33) ||
        r1_fifo_vp_eligible((1u << 18) | 0x0b7cu, 1)) return 40;
    puts("PASS: owned VP upload, exact byte order, truncation, correlation and window bounds");
    const u32 expected[] = {0x01000000, 0x01000000, 0x148, 0x480, 0x40000};
    for (unsigned run = 0; run < 2; ++run) {
        u8 data[20] = {1,0,0,0, 1,0,0,0, 0,0,1,0x48, 0,0,4,0, 0,4,0,0};
        surface_source = data;
        dispatched = 0;
        r1_surface_setup setup = {0};
        r1_fifo_begin(&t, 0, 24);
        r1_fifo_note(&t, 0, R1_SURFACE_SETUP);
        if (run) {
            if (!rsx_try_quick_run_observed(NULL, 0x200, data, 5, 1, NULL, &setup)) return 41;
        } else {
            for (u32 i = 0; i < 5; ++i) {
                const u32 v = r1_fifo_decode_word(data + 4 * i, i, 0x200 + 4 * i, &setup);
                rsx_process_method(NULL, 0x200 + 4 * i, v);
            }
        }
        surface_source = NULL;
        if (dispatched != 5 || memcmp(consumed, expected, sizeof expected) ||
            r1_fifo_commit_surface(&t, t.sequence - 1, 0, 0, &setup) ||
            !r1_fifo_commit_surface(&t, t.sequence, 0, 0, &setup) ||
            r1_fifo_commit_surface(&t, t.sequence, 0, 0, &setup)) return 42;
        setup.words[0] = 0;
        if (t.surface[0].count != 5 || memcmp(t.surface[0].words, expected, sizeof expected)) return 43;
        r1_fifo_finish(&t, 20);
        if (t.surface[0].count) return 44;
    }
    r1_surface_setup partial = {0};
    r1_fifo_begin(&t, 0, 24);
    r1_fifo_note(&t, 0, R1_SURFACE_SETUP);
    for (u32 i = 0; i < 4; ++i) r1_surface_word(&partial, i, 0x200 + 4 * i, expected[i]);
    if (r1_fifo_commit_surface(&t, t.sequence, 0, 0, &partial)) return 45;
    r1_surface_word(&partial, 4, 0x20c, 0);
    if (r1_fifo_commit_surface(&t, t.sequence, 0, 0, &partial)) return 46;
    const u32 other[] = {R1_SURFACE_SETUP | 0x40000000u, R1_SURFACE_SETUP | 0x2000u,
                         R1_SURFACE_SETUP + 4, (4u << 18) | 0x200u};
    const r1_surface_setup complete = {5, {0}};
    for (unsigned i = 0; i < sizeof other / sizeof other[0]; ++i) {
        r1_fifo_begin(&t, 0, 24);
        r1_fifo_note(&t, 0, other[i]);
        if (r1_fifo_commit_surface(&t, t.sequence, 0, 0, &complete)) return 47;
    }
    puts("PASS: surface setup scalar/quick-run parity, mutation, exclusions and revocation");
    for (unsigned mode = 0; mode < 10; ++mode) {
        const uint64_t stale = t.sequence;
        r1_fifo_begin(&t, 0, 24);
        r1_fifo_note(&t, 0, R1_BEGIN_END);
        r1_fifo_draw_word(&t, t.sequence, 0, 0, R1_BEGIN_END, mode == 1 ? 11 : 5, mode == 2);
        const u32 h = mode == 3 ? R1_DRAW_ARRAYS | 0x40000000u :
                      mode == 4 ? R1_DRAW_ARRAYS | 0x2000u :
                      mode == 5 ? R1_BEGIN_END : R1_DRAW_ARRAYS;
        r1_fifo_note(&t, 8, h);
        r1_fifo_draw_word(&t, mode == 6 ? stale : t.sequence, 1, 8, h, 0x02000000, mode != 7);
        r1_fifo_note(&t, 16, R1_BEGIN_END);
        r1_fifo_draw_word(&t, t.sequence, 1, 8, h, 1, 1);
        r1_fifo_draw_word(&t, t.sequence, 2, 16, R1_BEGIN_END, mode == 8 ? 5 : 0, 1);
        r1_fifo_finish(&t, mode == 9 ? 20 : 24);
        for (unsigned i = 0; i < 3; ++i)
            if (t.records[i].draw_pending || t.records[i].payload_valid != (mode == 0)) return 48;
    }
    puts("PASS: draw ownership rejects stale/revisited, nested, NI, wrong subchannel and incomplete walks");
    return 0;
}
