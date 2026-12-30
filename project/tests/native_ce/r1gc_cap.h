/* R1_GCC_CAP=<slots>: capture igGeomCullClip (jobmod 6dc2) slots for the
 * offline split fixture (tests/native_ce/gcc_split). Default off.
 *
 * tools/r1_gcc_cap.py wraps the driver loop's per-slot calls at 0x70E4:
 *   phase 0 before 63F8 (process slot), 1 after it, 2 after 6078 (status put).
 * One lane owns the capture: the first SPU context that reaches a chain start
 * (slot record word +0x38 = LS 0x7BB8 != -1: the slot carries a new arena
 * window) after R1_GCC_CAP_SKIP slots (default 3000) have gone by. It records
 * whole chains until <slots> are taken, then closes the file at the next chain
 * start. Every GET/PUT that context issues from phase 0 on is recorded through
 * r1_record_dma (ce_spu.cmake) with the bytes it moves: phase 2 DMAs are the
 * next slot's fetch (6120), taken before its 'GCS0'.
 *
 * File (R1_GCC_CAP_FILE, default logs/gcc_cap.bin), little-endian records
 * { u32 tag, u32 bytes, payload }:
 *   'GCS0' u32 seq, chain_start, spu_id, image_id; gpr[128]; LS     (phase 0)
 *   'GCD0' u32 phase, cmd, lsa, ea, size; data[size]                 (DMA)
 *          PUT: LS bytes at lsa, GET: guest bytes at ea, before the copy
 *   'GCR1' u32 seq; gpr[128]; LS                                     (phase 1)
 *   'GCR2' u32 seq; gpr[128]; LS[0x7B00, 0x7C00)                     (phase 2)
 */
#ifndef R1GC_CAP_H
#define R1GC_CAP_H
#include "spu_context.h"

extern volatile int g_r1gc_cap;   /* -1 unread, 0 off/done, 1 armed */
extern const spu_context* volatile g_r1gc_cap_cur;
void r1gc_cap_hook(spu_context* ctx, int phase);
void r1gc_cap_dma(const spu_context* spu, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size);
#define R1GC_CAP(ctx, phase) do { if (__builtin_expect(g_r1gc_cap != 0, 0)) r1gc_cap_hook(ctx, phase); } while (0)

#define R1GC_TAG(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

#ifdef R1GC_CAP_IMPL
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern uint8_t* vm_base;
volatile int g_r1gc_cap = -1;
const spu_context* volatile g_r1gc_cap_cur;
static spu_context* volatile s_gcc_owner;
static FILE* s_gcc_f;
static volatile long s_gcc_skip;
static long s_gcc_left;
static uint32_t s_gcc_seq, s_gcc_phase;
static int32_t s_gcc_img;

/* tail = bytes the caller writes right after (counted in the record length) */
static void r1gc_put(uint32_t tag, const void* a, uint32_t na, const void* b, uint32_t nb, uint32_t tail)
{
    const uint32_t h[2] = { tag, na + nb + tail };
    fwrite(h, 4, 2, s_gcc_f);
    if (na) fwrite(a, 1, na, s_gcc_f);
    if (nb) fwrite(b, 1, nb, s_gcc_f);
}
static uint32_t r1gc_ls32(const spu_context* ctx, uint32_t a)
{
    const uint8_t* p = ctx->ls + a;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void r1gc_close(void)
{
    g_r1gc_cap_cur = 0;
    g_r1gc_cap = 0;
    if (s_gcc_f) {
        fclose(s_gcc_f);
        fprintf(stderr, "[gcc-cap] done: %u slots\n", s_gcc_seq);
        s_gcc_f = 0;
    }
}
void r1gc_cap_hook(spu_context* ctx, int phase)
{
    if (g_r1gc_cap < 0) {
        const char* e = getenv("R1_GCC_CAP");
        const char* k = getenv("R1_GCC_CAP_SKIP");
        s_gcc_left = e ? strtol(e, 0, 0) : 0;
        s_gcc_skip = k ? strtol(k, 0, 0) : 3000;
        g_r1gc_cap = s_gcc_left > 0;
        if (!g_r1gc_cap) return;
    }
    if (phase == 0) {
        const int start = r1gc_ls32(ctx, 0x7BB8) != 0xFFFFFFFFu;
        if (!s_gcc_owner) {
            if (__atomic_load_n(&s_gcc_skip, __ATOMIC_RELAXED) > 0) {
                __atomic_fetch_sub(&s_gcc_skip, 1, __ATOMIC_RELAXED);
                return;
            }
            if (!start) return;
            spu_context* none = 0;
            if (!__atomic_compare_exchange_n(&s_gcc_owner, &none, ctx, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                return;
            const char* path = getenv("R1_GCC_CAP_FILE");
            s_gcc_f = fopen(path ? path : "logs/gcc_cap.bin", "wb");
            if (!s_gcc_f) s_gcc_f = fopen("gcc_cap.bin", "wb");
            if (!s_gcc_f) { r1gc_close(); return; }
            fprintf(stderr, "[gcc-cap] capturing %ld slots on spu %u\n", s_gcc_left, ctx->spu_id);
        }
        if (s_gcc_owner != ctx || !s_gcc_f) return;
        if (s_gcc_left <= 0 && start) { r1gc_close(); return; }
        s_gcc_left--;
        const uint32_t h[4] = { s_gcc_seq, (uint32_t)start, ctx->spu_id, (uint32_t)ctx->image_id };
        r1gc_put(R1GC_TAG('G', 'C', 'S', '0'), h, sizeof h, 0, 0, 16 * 128 + SPU_LS_SIZE);
        fwrite(ctx->gpr, 16, 128, s_gcc_f);
        fwrite(ctx->ls, 1, SPU_LS_SIZE, s_gcc_f);
        s_gcc_phase = 0;
        s_gcc_img = ctx->image_id;
        g_r1gc_cap_cur = ctx;
        return;
    }
    if (g_r1gc_cap_cur != ctx) return;
    s_gcc_phase = (uint32_t)phase;
    if (phase == 1) {
        r1gc_put(R1GC_TAG('G', 'C', 'R', '1'), &s_gcc_seq, 4, ctx->gpr, 16 * 128, SPU_LS_SIZE);
        fwrite(ctx->ls, 1, SPU_LS_SIZE, s_gcc_f);
    } else {
        r1gc_put(R1GC_TAG('G', 'C', 'R', '2'), &s_gcc_seq, 4, ctx->gpr, 16 * 128, 0x100);
        fwrite(ctx->ls + 0x7B00, 1, 0x100, s_gcc_f);
        s_gcc_seq++;
        fflush(s_gcc_f);
    }
}
void r1gc_cap_dma(const spu_context* spu, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size)
{
    if (!s_gcc_f || spu != g_r1gc_cap_cur || size > 0x4000u || spu->image_id != s_gcc_img) return;
    const uint32_t h[5] = { s_gcc_phase, cmd, lsa, ea, size };
    const int put = (cmd & 0xF0u) == 0x20u;
    lsa &= SPU_LS_MASK;
    if (put && lsa + size > SPU_LS_SIZE) return;
    r1gc_put(R1GC_TAG('G', 'C', 'D', '0'), h, sizeof h, put ? spu->ls + lsa : vm_base + ea, size, 0);
}
#endif
#endif
