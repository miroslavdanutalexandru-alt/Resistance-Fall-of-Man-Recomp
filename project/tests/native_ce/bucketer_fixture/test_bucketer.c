/* Native IGG::SpuBucketer (project/rfom_bucketer.h) against the lifted SPU job
 * 2c35198139bb: the job body 0x4098 runs from the job's own image with the MFC
 * emulated over a fake big-endian main memory, the native sort runs on a copy,
 * and all of memory must match except record words 2-3 (stale SPU local store,
 * read by nobody), which the native leaves as the PPU's memset left them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"

volatile int g_spu_direct = 1;
uint8_t g_spu_stack_reset_hint[1024];
uint32_t g_spu_depth_guard_limit = 1u << 20;

#define MEM_SIZE (8u << 20)
#define DESC_EA 0x1000u
#define TABLE_EA 0x2000u
#define COUNTER_EA 0x3000u
#define ITEMS_EA 0x10000u
#define LINK_END 0x3FF80u
static uint8_t* g_mem;

static void fail(const char* what, spu_context* c)
{
    fprintf(stderr, "lifted run: %s (pc 0x%05X)\n", what, c ? (unsigned)c->pc : 0u);
    exit(2);
}

#ifdef BK_WATCH
static void bk_w(spu_context* c, uint32_t a, u128 v, int line) { if (((a & SPU_LS_MASK) & ~15u) == 0x3FFE0) fprintf(stderr, "write 3FFE0 at line %d val %08X\n", line, (unsigned)v._u32[0]); spu_ls_write128(c, a, v); }
#define spu_ls_write128(c, a, v) bk_w(c, a, v, __LINE__)
#endif
#include "funcs.inc"
#ifdef BK_WATCH
#undef spu_ls_write128
#endif

static void (*lookup(uint32_t pc))(spu_context*)
{
    for (size_t i = 0; i < sizeof k_funcs / sizeof k_funcs[0]; i++)
        if (k_funcs[i].pc == pc) return k_funcs[i].fn;
    return NULL;
}

void spu_indirect_branch(spu_context* ctx) { (void)ctx; fail("spu_indirect_branch called directly", ctx); }
void spu_indirect_branch_mt(spu_context* ctx) { spu_indirect_branch(ctx); }
void spu_stop(spu_context* ctx) { fail("stop", ctx); }
void spu_img_restore(spu_context* ctx, int32_t saved_img) { ctx->image_id = saved_img; }

/* Run pending transfers until control comes back to return_pc. */
static void drain(spu_context* c, uint32_t return_pc)
{
    for (void (*tf)(spu_context*); (tf = c->trampoline_fn) != NULL;) {
        c->trampoline_fn = NULL;
        c->steps++;
        if (tf != spu_indirect_branch) { tf(c); continue; }
        const uint32_t pc = c->pc & SPU_LS_MASK;
        if (getenv("BK_TRACE")) fprintf(stderr, "pc %05X lr %05X sp %05X [3FFE0]=%08X\n", pc, (unsigned)c->gpr[0]._u32[0], (unsigned)c->gpr[1]._u32[0], (unsigned)spu_ls_read128(c, 0x3FFE0)._u32[0]);
        if (pc == return_pc) return;
        void (*f)(spu_context*) = lookup(pc);
        if (!f) fail("branch to an unlifted address", c);
        f(c);
    }
}
void spu_drain_call(spu_context* ctx, uint32_t return_pc) { drain(ctx, return_pc); }
void spu_register_function(uint32_t pc, void (*fn)(spu_context*)) { (void)pc; (void)fn; }

static uint32_t ls32(spu_context* c, uint32_t a) { return spu_ls_read128(c, a & ~15u)._u32[(a >> 2) & 3]; }

static void xfer(spu_context* c, uint32_t lsa, uint32_t ea, uint32_t size, int put)
{
    if ((lsa & 15) != (ea & 15) || size > 16384 || ea + size > MEM_SIZE || lsa + size > SPU_LS_SIZE)
        fail("bad DMA", c);
    if (put) memcpy(g_mem + ea, c->ls + lsa, size);
    else memcpy(c->ls + lsa, g_mem + ea, size);
}

void spu_wrch(spu_context* c, uint32_t ch, u128 v)
{
    const uint32_t w = v._u32[0];
    switch (ch) {
    case MFC_LSA: c->mfc_lsa = w; return;
    case MFC_EAH: c->mfc_eah = w; return;
    case MFC_EAL: c->mfc_eal = w; return;
    case MFC_Size: c->mfc_size = w; return;
    case MFC_TagID: c->mfc_tag = w & 31; return;
    case MFC_WrTagMask: c->mfc_tag_mask = w; return;
    case MFC_WrTagUpdate: c->mfc_tag_status = c->mfc_tag_mask; return;
    case MFC_Cmd:
        switch (w & 0xFC) {
        case 0x40: xfer(c, c->mfc_lsa, c->mfc_eal, c->mfc_size, 0); return;
        case 0x20: xfer(c, c->mfc_lsa, c->mfc_eal, c->mfc_size, 1); return;
        case 0x24: case 0x44: {
            uint32_t lsa = c->mfc_lsa;
            for (uint32_t e = 0; e < c->mfc_size; e += 8) {
                const uint32_t sz = ls32(c, c->mfc_eal + e) & 0x7FFF, ea = ls32(c, c->mfc_eal + e + 4);
                lsa = (lsa + 15) & ~15u;
                lsa |= ea & 15;
                xfer(c, lsa, ea, sz, (w & 0xFC) == 0x24);
                lsa += sz;
            }
            return;
        }
        default: fail("MFC command", c);
        }
    default: fail("channel write", c);
    }
}
u128 spu_rdch(spu_context* c, uint32_t ch)
{
    if (ch == MFC_RdTagStat) return spu_make_preferred_u32(c->mfc_tag_status);
    fail("channel read", c);
    return spu_make_preferred_u32(0);
}

#include "rfom_bucketer.h"

static spu_context g_ctx;
static void run_lifted(void)
{
    spu_context* c = &g_ctx;
    memset(c, 0, sizeof *c);
    c->ls = c->ls_store;
    for (size_t i = 0; i < sizeof k_segs / sizeof k_segs[0]; i++) memcpy(c->ls + k_segs[i].va, k_segs[i].p, k_segs[i].n);
    spu_ls_write128(c, 0x3DA40, spu_make_preferred_u32(DESC_EA));
    spu_ls_write128(c, 0x3DA30, spu_make_preferred_u32(TABLE_EA));
    spu_ls_write128(c, 0x3DA20, spu_make_preferred_u32(COUNTER_EA));
    for (uint32_t t = 0; t < 4; t++) spu_ls_write128(c, 0x3DA50 + t * 16, spu_make_preferred_u32(1 + t));
    c->gpr[1] = spu_make_preferred_u32(0x3FFD0);
    c->gpr[0] = spu_make_preferred_u32(LINK_END);
    c->gpr[3] = spu_make_preferred_u32(0);
    c->steps = 1;
    c->pc = 0x4098;
    c->trampoline_fn = spu_indirect_branch;
    drain(c, LINK_END);
    if ((c->pc & SPU_LS_MASK) != LINK_END) fail("job did not return", c);
}

static uint64_t s_rng;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return (uint32_t)(s_rng >> 16);
}

int main(void)
{
    /* No 0: the job's pipelined loops wrap at n = 0 and hang the real SPU too,
     * so the game never kicks an empty list (the native returns no records). */
    static const uint32_t counts[] = { 1, 2, 15, 16, 17, 100, 1023, 1024, 1025, 4096, 6964, 6965, 6966,
                                       8000, 11143, 11144, 11145, 20000 };
    g_mem = malloc(MEM_SIZE);
    uint8_t* ref = malloc(MEM_SIZE);
    uint8_t* scratch = malloc(RFOM_BUCKETER_MAX * 16);
    unsigned cases = 0, bad = 0;
    for (size_t ci = 0; ci < sizeof counts / sizeof counts[0]; ci++)
        for (unsigned mode = 0; mode < 4; mode++) {
            const uint32_t n = counts[ci];
            s_rng = 0x9E3779B97F4A7C15ull ^ (n * 0x100000001B3ull) ^ mode;
            for (uint32_t i = 0; i < MEM_SIZE; i += 4) rfom_bk_st32(g_mem + i, rnd() ^ (rnd() << 16));
            memset(g_mem + TABLE_EA, 0, 0x6B0);
            rfom_bk_st32(g_mem + DESC_EA, ITEMS_EA);
            rfom_bk_st32(g_mem + DESC_EA + 4, n);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t k = rnd() ^ (rnd() << 16);
                if (mode == 1) k &= 0x007F0F0Fu | (rnd() << 23);  /* few digits: many ties */
                if (mode == 2) k = (k & 0xFF800000u) | (rnd() % 107u) << 16 | (rnd() % 8u);
                if (mode == 3) k = (rnd() % 4u) << 16;
                rfom_bk_st32(g_mem + ITEMS_EA + i * 16, k);
                rfom_bk_st32(g_mem + ITEMS_EA + i * 16 + 4, i);  /* unique: order changes show */
            }
            memcpy(ref, g_mem, MEM_SIZE);
            const uint32_t key0 = rfom_bk_be32(g_mem + ITEMS_EA);
            rfom_bucketer_run(ref, DESC_EA, TABLE_EA, scratch);
            run_lifted();
            {   /* guard against a vacuous pass: the job must write records and sort */
                unsigned recs = 0;
                for (unsigned k = 0; k < 128; k++) recs += rfom_bk_be32(g_mem + TABLE_EA + k * 16 + 4) != 0;
                uint32_t moved = 0;
                for (uint32_t i = 1; i < n && i < RFOM_BUCKETER_MAX; i++) moved |= rfom_bk_be32(g_mem + ITEMS_EA + i * 16 + 4) != i;
                if (!recs || (n >= 100 && mode == 0 && !moved)) { bad++; printf("n=%u mode=%u: lifted job wrote no records or did not sort (key0 %08X)\n", n, mode, key0); }
            }
            /* Record words 2-3: the SPU's are stale local store, the native's stay as zeroed. */
            for (unsigned k = 0; k < 128; k++) {
                uint8_t* r = ref + TABLE_EA + k * 16 + 8;
                if (rfom_bk_be32(ref + TABLE_EA + k * 16 + 4)) {
                    if (k < 107 && (rfom_bk_be32(r) | rfom_bk_be32(r + 4))) { bad++; printf("n=%u mode=%u k=%u words 2-3 not zero\n", n, mode, k); }
                    memcpy(r, g_mem + TABLE_EA + k * 16 + 8, 8);
                }
            }
            cases++;
            if (memcmp(ref, g_mem, MEM_SIZE)) {
                bad++;
                uint32_t a = 0;
                while (ref[a] == g_mem[a]) a++;
                printf("n=%u mode=%u: first difference at 0x%X (native %02X lifted %02X)\n", n, mode, a, ref[a], g_mem[a]);
            }
        }
    printf("bucketer: %u cases, %u mismatches\n", cases, bad);
    return bad != 0;
}
