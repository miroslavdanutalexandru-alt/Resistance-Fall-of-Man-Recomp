/* igGeomCullClip (jobmod 6dc2) split fixture: is the per-slot work of the
 * driver loop at 0x70E4 (6120 fetch, 63F8 process, 6078 status) separable
 * across workers? Runs the whole lifted image (the game's build of it) on
 * slots captured with R1_GCC_CAP (r1gc_cap.h) and an MFC that replays the
 * captured transfers:
 *  (i)   serial: each slot from its own snapshot reproduces the captured
 *        GET/PUT stream, registers and local store after 63F8 and 6078;
 *  (ii)  independence: a chain's slot k started from the chain's first slot
 *        (its state after 63F8) plus only slot k's own fetch (the 6120 DMAs)
 *        and registers; variants add the control block 0x7B00-0x7C00 or the
 *        whole 0x7000-0x8000 when the plain one differs;
 *  (iii) relocation: slot k with the arena cursor 0x7B5C / limit 0x7B60
 *        moved by a multiple of 128: every PUT word classified as equal,
 *        moved by the delta, or other;
 *  (iv)  split N = 1..3: contiguous slot ranges per worker, each from the
 *        chain start with its own cursor, stitched in order (cursor prefix
 *        sum, arena words relocated), final guest image vs the serial one.
 *  (v)   2-wide pipeline: slot k from the state after k-2, merged into the
 *        lane's LS after k-1.
 * York result (2026-12-30): (i) exact, (iii) clean, (ii)/(iv)/(v) not: from
 * slot +3 on a slot reads an LS cache (0x13D80-0x17000) the previous one wrote.
 * usage: test_r1gc_split <gcc_cap.bin>; env R1GC_CARRIED=<n> prints the
 * carried words n slots need.
 * env R1_NATIVE_JOBS (hex, default 107 = the game's: 6dc2 kernels lifted). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"
#include "r1gc_cap.h"
#include "r1nj_stats.h"
SPU_THREAD_LOCAL r1nj_stats* g_r1nj_tls;
static r1nj_stats s_nj_stats;
r1nj_stats* r1nj_stats_slot(void) { return g_r1nj_tls = &s_nj_stats; }

#define IMG(x) jobmod_6dc227fd2bd4_e3378_##x
void IMG(spu_func_000063F8)(spu_context*);
void IMG(spu_func_00006078)(spu_context*);
void IMG(spu_recomp_register)(void);

/* ---- what the lifted image links against ---- */
volatile int g_r1gc_cap = 0;
const spu_context* volatile g_r1gc_cap_cur;
void r1gc_cap_hook(spu_context* ctx, int phase) { (void)ctx; (void)phase; }
unsigned long long g_r1gc_42C8_iters, g_r1gc_42C8_stops, g_r1gc_4410_iters;
int g_r1gc_off;
volatile long long g_r1_native_jobs = -1;
long long r1_native_jobs_init(void)
{
    const char* e = getenv("R1_NATIVE_JOBS");
    return g_r1_native_jobs = e ? strtoll(e, 0, 16) & 0x7FF : 0x107;
}
volatile int g_spu_selfloop_ce = 1;
int spu_selfloop_ce_init(void) { return 1; }
volatile int g_spu_direct = 1;
int g_spu_hop_slow;
volatile int g_yz_lockstep_on;
unsigned g_spu_stack_reset_count;
uint8_t g_spu_stack_reset_hint[1024];
void* volatile g_pm_flow_ctx;
uint32_t g_pm_flow_buf[8192];
volatile unsigned g_pm_flow_n;
uint32_t g_spu_depth_guard_limit = 1u << 20;
int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t lsa, int is_write, const uint8_t* p, uint32_t pc, uint32_t lr)
{ (void)lsa; (void)is_write; (void)p; (void)pc; (void)lr; abort(); }

static void (*s_fn[SPU_LS_SIZE / 4])(spu_context*);
void spu_register_function(uint32_t addr, void (*fn)(spu_context*)) { s_fn[(addr & SPU_LS_MASK) >> 2] = fn; }
void (*spu_lifted_lookup(const spu_context* ctx, uint32_t lsa))(spu_context*)
{ (void)ctx; return s_fn[(lsa & SPU_LS_MASK) >> 2]; }

static int s_fail;
static char s_why[256];
#define FAILF(...) do { if (!s_fail++) snprintf(s_why, sizeof s_why, __VA_ARGS__); } while (0)

void spu_indirect_branch(spu_context* ctx)
{
    void (*fn)(spu_context*) = spu_lifted_lookup(ctx, ctx->pc);
    if (!fn) { FAILF("no lifted code at 0x%05X", (unsigned)ctx->pc); ctx->stop_request = 1; return; }
    fn(ctx);
}
void spu_drain_call(spu_context* ctx, uint32_t return_pc)
{
    for (int guard = 0;; guard++) {
        while (SPU_TRAMPOLINE_FN(ctx)) {
            if (s_fail || ctx->stop_request) { SPU_TRAMPOLINE_FN(ctx) = 0; return; }
            if (SPU_TRAMPOLINE_FN(ctx) == spu_indirect_branch &&
                (ctx->pc & SPU_LS_MASK) == (return_pc & SPU_LS_MASK)) {
                SPU_TRAMPOLINE_FN(ctx) = 0;
                return;
            }
            void (*fn)(spu_context*) = SPU_TRAMPOLINE_FN(ctx);
            SPU_TRAMPOLINE_FN(ctx) = 0;
            ctx->drain_ret_pc = return_pc & SPU_LS_MASK;
            ctx->steps++;
            fn(ctx);
        }
        if ((ctx->pc & SPU_LS_MASK) == (return_pc & SPU_LS_MASK) || s_fail) return;
        void (*fn)(spu_context*) = spu_lifted_lookup(ctx, ctx->pc);
        if (!fn || guard > 1000000) { FAILF("drain to 0x%05X stuck at 0x%05X", return_pc, (unsigned)ctx->pc); return; }
        fn(ctx);
    }
}
void spu_img_restore(spu_context* ctx, int32_t saved_img) { ctx->image_id = saved_img; }
void spu_depth_guard(spu_context* ctx) { (void)ctx; }
int spu_tailret_enabled(void) { return 0; }
void spu_hop_init(void) { g_spu_hop_slow = 0; }
void spu_hop_ls0_end(spu_context* ctx) { FAILF("job end at LS 0"); ctx->stop_request = 1; }
void spu_check_stack_reset(spu_context* ctx, void (*fn)(spu_context*)) { (void)ctx; (void)fn; }
void spu_direct_init(void) { g_spu_direct = 1; }
void (*spu_take_interrupt(spu_context* ctx, void (*tf)(spu_context*)))(spu_context*) { (void)ctx; return tf; }
void spu_irqwait_diag(spu_context* ctx) { (void)ctx; }
void spu_stop(spu_context* ctx, uint32_t code) { FAILF("stop 0x%X at 0x%05X", code, (unsigned)ctx->pc); ctx->stop_request = 1; }

/* ---- capture ---- */
typedef struct { uint32_t phase, cmd, lsa, ea, size; const uint8_t* data; } dma_t;
typedef struct {
    uint32_t seq, start, spu_id, image_id;
    const u128 *gpr0, *gpr1, *gpr2;
    const uint8_t *ls0, *ls1, *ls2;   /* ls2 = 0x7B00..0x7C00 after 6078 */
    dma_t* pre; int npre;             /* 6120 fetch of this slot (phase 2 of the previous one) */
    dma_t* dma; int ndma;             /* 63F8 (phase 0) and 6078 (phase 1) */
    int chain;                        /* index of this chain's first slot */
} slot_t;
static slot_t* S;
static int NS;

static uint32_t rd32le(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wbe32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static int load(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); return 0; }
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); return 0; }
    fclose(f);
    int cap = 64;
    S = calloc((size_t)cap, sizeof *S);
    dma_t* pend = 0; int npend = 0, cpend = 0;
    slot_t* cur = 0;
    for (long o = 0; o + 8 <= n;) {
        const uint32_t tag = rd32le(b + o);
        uint32_t len = rd32le(b + o + 4);
        /* captures before the length fix counted only the header part */
        if (tag == R1GC_TAG('G', 'C', 'S', '0') && len == 16) len += 16 * 128 + SPU_LS_SIZE;
        else if (tag == R1GC_TAG('G', 'C', 'R', '1') && len == 4 + 16 * 128) len += SPU_LS_SIZE;
        else if (tag == R1GC_TAG('G', 'C', 'R', '2') && len == 4 + 16 * 128) len += 0x100;
        const uint8_t* p = b + o + 8;
        if (o + 8 + (long)len > n) break;
        o += 8 + len;
        if (tag == R1GC_TAG('G', 'C', 'S', '0')) {
            if (NS == cap) { cap *= 2; S = realloc(S, (size_t)cap * sizeof *S); }
            cur = &S[NS++];
            memset(cur, 0, sizeof *cur);
            cur->seq = rd32le(p); cur->start = rd32le(p + 4); cur->spu_id = rd32le(p + 8); cur->image_id = rd32le(p + 12);
            cur->gpr0 = (const u128*)(p + 16);
            cur->ls0 = p + 16 + 2048;
            cur->pre = pend; cur->npre = npend;
            pend = 0; npend = cpend = 0;
        } else if (tag == R1GC_TAG('G', 'C', 'D', '0')) {
            dma_t d = { rd32le(p), rd32le(p + 4), rd32le(p + 8), rd32le(p + 12), rd32le(p + 16), p + 20 };
            if (d.phase == 2 || !cur) {
                if (npend == cpend) { cpend = cpend ? cpend * 2 : 16; pend = realloc(pend, (size_t)cpend * sizeof d); }
                pend[npend++] = d;
            } else {
                if ((cur->ndma & (cur->ndma - 1)) == 0 || !cur->ndma)
                    cur->dma = realloc(cur->dma, (size_t)(cur->ndma ? cur->ndma * 2 : 16) * sizeof d);
                cur->dma[cur->ndma++] = d;
            }
        } else if (tag == R1GC_TAG('G', 'C', 'R', '1') && cur) {
            cur->gpr1 = (const u128*)(p + 4); cur->ls1 = p + 4 + 2048;
        } else if (tag == R1GC_TAG('G', 'C', 'R', '2') && cur) {
            cur->gpr2 = (const u128*)(p + 4); cur->ls2 = p + 4 + 2048;
        }
    }
    while (NS && !S[NS - 1].ls2) NS--;
    int chain = -1;
    for (int i = 0; i < NS; i++) {
        if (S[i].start) chain = i;
        S[i].chain = chain;
    }
    return NS;
}

/* ---- replay MFC ---- */
typedef struct { uint32_t ea, size; uint8_t* data; int slot; } put_t;
static const slot_t* s_rs;     /* slot being replayed */
static int s_next;             /* next captured transfer expected */
static int s_mism;             /* transfers that left the captured order */
static uint32_t s_rel_lo, s_rel_hi, s_rel_d;   /* arena window shifted by s_rel_d (iii, iv) */
static put_t* s_out; static int s_nout, s_cout;
static int s_out_slot;
static int s_glo = -1, s_ghi = -1;   /* (vi): serve unmatched GETs from these slots' captured GETs */
static int s_gmiss;

static void emit_put(uint32_t ea, uint32_t size, const uint8_t* src)
{
    if (s_nout == s_cout) { s_cout = s_cout ? s_cout * 2 : 256; s_out = realloc(s_out, (size_t)s_cout * sizeof *s_out); }
    put_t* q = &s_out[s_nout++];
    q->ea = ea; q->size = size; q->slot = s_out_slot;
    q->data = malloc(size ? size : 1);
    memcpy(q->data, src, size);
}
static void xfer(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t cmd)
{
    const int put = (cmd & 0xF0u) == 0x20u;
    lsa &= SPU_LS_MASK;
    if (lsa + size > SPU_LS_SIZE) { FAILF("DMA past LS end"); return; }
    if (!put && (cmd & 0xF0u) != 0x40u) { FAILF("MFC cmd 0x%X", cmd); return; }
    const uint32_t cea = ea - s_rel_lo < s_rel_hi - s_rel_lo ? ea - s_rel_d : ea;   /* captured address */
    if (s_next < s_rs->ndma) {
        const dma_t* d = &s_rs->dma[s_next];
        if (d->cmd == cmd && (d->lsa & SPU_LS_MASK) == lsa && d->ea == cea && d->size == size) {
            s_next++;
            if (put) emit_put(ea, size, ctx->ls + lsa);
            else memcpy(ctx->ls + lsa, d->data, size);
            return;
        }
    }
    s_mism++;
    if (put) { emit_put(ea, size, ctx->ls + lsa); return; }
    for (int i = 0; i < s_rs->ndma; i++) {
        const dma_t* d = &s_rs->dma[i];
        if ((d->cmd & 0xF0u) == 0x40u && d->ea == cea && d->size == size) {
            memcpy(ctx->ls + lsa, d->data, size);
            return;
        }
    }
    for (int k = s_glo; k >= 0 && k <= s_ghi; k++)
        for (int i = 0; i < S[k].ndma; i++) {
            const dma_t* d = &S[k].dma[i];
            if ((d->cmd & 0xF0u) == 0x40u && cea >= d->ea && cea + size <= d->ea + d->size) {
                memcpy(ctx->ls + lsa, d->data + (cea - d->ea), size);
                return;
            }
        }
    if (s_glo >= 0) { s_gmiss++; memset(ctx->ls + lsa, 0, size); return; }
    FAILF("GET 0x%08X+0x%X not in the slot's capture", ea, size);
    memset(ctx->ls + lsa, 0, size);
}
static void mfc_cmd(spu_context* ctx, uint32_t cmd)
{
    if ((cmd & 0xF0u) == 0xC0u) { ctx->mfc_tag_status = ctx->mfc_tag_mask; return; }   /* barrier / sync / eieio: ordering only */
    if (cmd & 4u) {
        const uint32_t n = ctx->mfc_size / 8u;
        uint32_t dest = ctx->mfc_lsa;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t el = (ctx->mfc_eal + i * 8u) & SPU_LS_MASK;
            const uint32_t sf = be32(ctx->ls + el), eal = be32(ctx->ls + el + 4);
            if (sf >> 31) FAILF("list stall-and-notify");
            const uint32_t sz = sf & 0x7FFFu;
            if (sz) {
                xfer(ctx, (dest & ~15u) | (eal & 15u), eal, sz, cmd);
                dest = (dest & ~15u) + ((sz + 15u) & ~15u);
            }
        }
    } else {
        xfer(ctx, ctx->mfc_lsa, ctx->mfc_eal, ctx->mfc_size, cmd);
    }
    ctx->mfc_tag_status = ctx->mfc_tag_mask;
}
void spu_wrch(spu_context* ctx, uint32_t ch, u128 v)
{
    switch (ch) {
    case MFC_LSA: ctx->mfc_lsa = v._u32[0]; return;
    case MFC_EAH: ctx->mfc_eah = v._u32[0]; return;
    case MFC_EAL: ctx->mfc_eal = v._u32[0]; return;
    case MFC_Size: ctx->mfc_size = v._u32[0]; return;
    case MFC_TagID: ctx->mfc_tag = v._u32[0] & 0x1F; return;
    case MFC_WrTagMask: ctx->mfc_tag_mask = v._u32[0]; ctx->mfc_tag_status = v._u32[0]; return;
    case MFC_WrTagUpdate: ctx->mfc_tag_status = ctx->mfc_tag_mask; return;
    case MFC_Cmd: mfc_cmd(ctx, v._u32[0] & 0xFFu); return;
    default: FAILF("wrch %u", ch); return;
    }
}
u128 spu_rdch(spu_context* ctx, uint32_t ch)
{
    if (ch == MFC_RdTagStat) return spu_make_preferred_u32(ctx->mfc_tag_status);
    FAILF("rdch %u", ch);
    return spu_make_preferred_u32(0);
}
uint32_t spu_rchcnt(spu_context* ctx, uint32_t ch) { (void)ctx; FAILF("rchcnt %u", ch); return 1; }

/* ---- running a slot ---- */
static spu_context C;
static uint8_t LS[SPU_LS_SIZE];
static u128 s_r3;   /* r3 after 63F8 (its result, input of 6078) */

static void call(spu_context* c, void (*fn)(spu_context*), uint32_t link)
{
    c->gpr[0] = spu_link(link);
    c->drain_ret_pc = link;
    c->host_depth = 1;
    SPU_TRAMPOLINE_FN(c) = 0;
    fn(c);
    spu_drain_call(c, link);
    c->host_depth = 0;
    if ((c->pc & SPU_LS_MASK) != link) FAILF("returned to 0x%05X, not 0x%05X", (unsigned)c->pc, link);
}
/* Run 63F8 and 6078 as the driver does, from registers g and LS ls (copied). */
static void run_slot(const slot_t* s, const u128* g, const uint8_t* ls, int with6078)
{
    memset(&C, 0, sizeof C);
    memcpy(C.gpr, g, sizeof C.gpr);
    memcpy(LS, ls, SPU_LS_SIZE);
    C.ls = LS;
    C.spu_id = s->spu_id;
    C.image_id = (int32_t)s->image_id;
    C.policy_mode = 1;
    C.steps = 1;
    C.pc = 0x70FC;
    s_rs = s; s_next = 0; s_mism = 0;
    s_out_slot = (int)(s - S);
    call(&C, IMG(spu_func_000063F8), 0x7100);
    s_r3 = C.gpr[3];
    if (!with6078 || s_fail) return;
    C.gpr[4] = spu_ori(C.gpr[3], 0);
    C.gpr[3] = spu_ls_read128(&C, C.gpr[1]._u32[0] + 0x20);
    call(&C, IMG(spu_func_00006078), 0x710C);
}
static void clear_out(void)
{
    for (int i = 0; i < s_nout; i++) free(s_out[i].data);
    s_nout = 0;
}
static int first_diff(const uint8_t* a, const uint8_t* b, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) if (a[i] != b[i]) return (int)i;
    return -1;
}
static int gpr_diffs(const u128* a, const u128* b)
{
    int n = 0;
    for (int r = 0; r < 128; r++) n += memcmp(&a[r], &b[r], 16) != 0;
    return n;
}
/* Captured PUTs of a slot vs replayed ones (s_out from index o). */
static int puts_equal(const slot_t* s, int o, int phase_max)
{
    int k = o;
    for (int i = 0; i < s->ndma; i++) {
        const dma_t* d = &s->dma[i];
        if ((d->cmd & 0xF0u) != 0x20u || (int)d->phase > phase_max) continue;
        if (k >= s_nout || s_out[k].ea != d->ea || s_out[k].size != d->size || memcmp(s_out[k].data, d->data, d->size))
            return 0;
        k++;
    }
    return k == s_nout;
}

/* (i) */
static int check_serial(void)
{
    int bad = 0, xfers = 0, puts = 0;
    for (int i = 0; i < NS; i++) {
        const slot_t* s = &S[i];
        s_fail = 0;
        clear_out();
        run_slot(s, s->gpr0, s->ls0, 0);
        const int ls1 = first_diff(LS, s->ls1, SPU_LS_SIZE), g1 = gpr_diffs(C.gpr, s->gpr1);
        const int n63 = s_next;
        if (!s_fail) {
            C.gpr[4] = spu_ori(C.gpr[3], 0);
            C.gpr[3] = spu_ls_read128(&C, C.gpr[1]._u32[0] + 0x20);
            call(&C, IMG(spu_func_00006078), 0x710C);
        }
        const int ls2 = first_diff(LS + 0x7B00, s->ls2, 0x100), g2 = gpr_diffs(C.gpr, s->gpr2);
        const int ok = !s_fail && ls1 < 0 && !g1 && ls2 < 0 && !g2 && s_next == s->ndma && !s_mism && puts_equal(s, 0, 1);
        xfers += s->ndma;
        for (int k = 0; k < s_nout; k++) puts++;
        if (!ok) {
            if (bad++ < 8)
                printf("  (i) slot %u FAIL: %s ls1 diff %s0x%05X, gpr1 %d, after 6078 ls 0x7B00+%d gpr %d, transfers %d/%d (63F8 %d) off-order %d\n",
                       s->seq, s_fail ? s_why : "", ls1 < 0 ? "none " : "at ", ls1 < 0 ? 0 : ls1, g1, ls2, g2,
                       s_next, s->ndma, n63, s_mism);
        }
    }
    printf("(i) serial replay: %d/%d slots identical (%d transfers, %d PUTs)\n", NS - bad, NS, xfers, puts);
    return bad;
}

/* LS after slot i's 63F8 + 6078 as captured. */
static void ls_after(int i, uint8_t* out)
{
    memcpy(out, S[i].ls1, SPU_LS_SIZE);
    memcpy(out + 0x7B00, S[i].ls2, 0x100);
}
static uint8_t TMP[SPU_LS_SIZE], BASE[SPU_LS_SIZE];
/* Slot k's start built from base: its own fetch (6120 GETs) and optional ranges. */
static void synth(int k, const uint8_t* base, uint32_t lo, uint32_t hi)
{
    memcpy(TMP, base, SPU_LS_SIZE);
    for (int i = 0; i < S[k].npre; i++) {
        const dma_t* d = &S[k].pre[i];
        if ((d->cmd & 0xF0u) == 0x40u) memcpy(TMP + (d->lsa & SPU_LS_MASK), d->data, d->size);
    }
    if (hi > lo) memcpy(TMP + lo, S[k].ls0 + lo, hi - lo);
    /* the driver's own writes between slots (6030 zeroes 0x7B4C/0x7B50, 6120 status
     * 2 at 0x7B80, 70A0 stack cells sp+0x20 / sp+0x30) and the output cursor 0x7B5C */
    static const uint32_t W[] = { 0x7B4C, 0x7B50, 0x7B5C, 0x7B80 };
    for (int i = 0; i < 4; i++) memcpy(TMP + W[i], S[k].ls0 + W[i], 4);
    const uint32_t sp = S[k].gpr0[1]._u32[0] & SPU_LS_MASK;
    memcpy(TMP + sp + 0x20, S[k].ls0 + sp + 0x20, 4);
    memcpy(TMP + sp + 0x30, S[k].ls0 + sp + 0x30, 4);
}

/* (ii) */
static int s_variant = -1;   /* the smallest start that reproduced every slot */
static int check_independent(void)
{
    static const struct { const char* name; uint32_t lo, hi; } V[] = {
        { "fetch only", 0, 0 }, { "fetch + 0x7B00-0x7C00", 0x7B00, 0x7C00 }, { "fetch + 0x7000-0x8000", 0x7000, 0x8000 },
    };
    int tested = 0, okv[3] = { 0, 0, 0 };
    for (int k = 0; k < NS; k++) {
        if (S[k].start || S[k].chain < 0) continue;
        tested++;
        ls_after(S[k].chain, BASE);
        for (int v = 0; v < 3; v++) {
            synth(k, BASE, V[v].lo, V[v].hi);
            s_fail = 0;
            clear_out();
            run_slot(&S[k], S[k].gpr0, TMP, 1);
            const int ok = !s_fail && puts_equal(&S[k], 0, 1) && !memcmp(s_r3._u32, S[k].gpr1[3]._u32, 16);
            okv[v] += ok;
            if (!ok && v == 0 && tested <= 4) {
                int nd = 0;
                printf("  (ii) slot %u (chain %u) fetch-only differs%s%s; start words that differ in 0x7000-0x8000:",
                       S[k].seq, S[S[k].chain].seq, s_fail ? ": " : "", s_fail ? s_why : "");
                for (uint32_t a = 0x7000; a < 0x8000; a += 4)
                    if (be32(TMP + a) != be32(S[k].ls0 + a) && nd++ < 12)
                        printf(" %04X:%08X>%08X", a, be32(TMP + a), be32(S[k].ls0 + a));
                printf(" (%d)\n", nd);
            }
        }
    }
    for (int v = 0; v < 3; v++) {
        printf("(ii) independence, %s: %d/%d slots reproduce their PUTs and r3\n", V[v].name, okv[v], tested);
        if (s_variant < 0 && tested && okv[v] == tested) s_variant = v;
    }
    return tested && s_variant < 0;
}

/* Which words of slot k's true start (vs the chain-start synthesis) it needs:
 * revert 4 KB blocks, then words in the blocks that matter, keeping each revert
 * that still reproduces the slot. */
static int slot_ok(int k, const uint8_t* ls)
{
    s_fail = 0;
    clear_out();
    run_slot(&S[k], S[k].gpr0, ls, 1);
    return !s_fail && puts_equal(&S[k], 0, 1) && !memcmp(s_r3._u32, S[k].gpr1[3]._u32, 16);
}
static uint8_t CUR[SPU_LS_SIZE];
static void carried(int k)
{
    ls_after(S[k].chain, BASE);
    synth(k, BASE, 0, 0);   /* TMP = synthesized start */
    memcpy(CUR, S[k].ls0, SPU_LS_SIZE);
    if (!slot_ok(k, CUR)) { printf("  carried slot %u: true start fails\n", S[k].seq); return; }
    for (uint32_t b = 0; b < SPU_LS_SIZE; b += 0x1000) {
        if (!memcmp(CUR + b, TMP + b, 0x1000)) continue;
        uint8_t keep[0x1000];
        memcpy(keep, CUR + b, 0x1000);
        memcpy(CUR + b, TMP + b, 0x1000);
        if (slot_ok(k, CUR)) continue;
        memcpy(CUR + b, keep, 0x1000);
        for (uint32_t w = b; w < b + 0x1000; w += 4) {
            if (!memcmp(CUR + w, TMP + w, 4)) continue;
            uint32_t kw;
            memcpy(&kw, CUR + w, 4);
            memcpy(CUR + w, TMP + w, 4);
            if (!slot_ok(k, CUR)) memcpy(CUR + w, &kw, 4);
        }
    }
    int n = 0;
    printf("  carried slot %u (chain %u, +%d):", S[k].seq, S[S[k].chain].seq, k - S[k].chain);
    for (uint32_t w = 0; w < SPU_LS_SIZE; w += 4)
        if (memcmp(CUR + w, TMP + w, 4) && n++ < 24) printf(" %05X:%08X(syn %08X)", w, be32(CUR + w), be32(TMP + w));
    printf(" -> %d words%s\n", n, slot_ok(k, CUR) ? "" : " (final check FAILS)");
}

/* (v) 2-wide pipeline: slot k on a helper from the state after slot k-2 (its own
 * fetch, driver words, cursor) while the lane runs k-1; then the lane's LS after
 * k-1 takes every byte the helper changed. Is that the serial state after k? */
static uint8_t HB[SPU_LS_SIZE], MG[SPU_LS_SIZE];
static int check_pair(void)
{
    int tested = 0, run_ok = 0, merge_ok = 0, shown = 0;
    for (int k = 0; k < NS; k++) {
        if (S[k].chain < 0 || k - S[k].chain < 2) continue;
        tested++;
        ls_after(k - 2, HB);
        synth(k, HB, 0, 0);
        if (!slot_ok(k, TMP)) continue;
        run_ok++;
        ls_after(k - 2, HB);
        ls_after(k - 1, MG);
        for (uint32_t i = 0; i < SPU_LS_SIZE; i++) if (LS[i] != HB[i]) MG[i] = LS[i];   /* vs after k-2 */
        /* the slot's start words written by the driver, as the serial run has them */
        ls_after(k, HB);
        int nd = 0, first = -1;
        for (uint32_t w = 0; w < SPU_LS_SIZE; w += 4)
            if (memcmp(MG + w, HB + w, 4)) { if (first < 0) first = (int)w; nd++; }
        merge_ok += nd == 0;
        if (nd && shown++ < 6) {
            printf("  (v) slot %u (+%d): merged LS differs in %d words, first %05X:", S[k].seq, k - S[k].chain, nd, first);
            for (uint32_t w = (uint32_t)first, m = 0; w < SPU_LS_SIZE && m < 10; w += 4)
                if (memcmp(MG + w, HB + w, 4)) { printf(" %05X:%08X>%08X", w, be32(MG + w), be32(HB + w)); m++; }
            printf("\n");
        }
    }
    printf("(v) 2-wide pipeline (merge counted over the slots that reproduce): %d slots, %d reproduce from after k-2, %d merge to the serial LS\n", tested, run_ok, merge_ok);
    return run_ok != tested || merge_ok != tested;
}

/* (iii) */
static int check_reloc(void)
{
    const uint32_t D = 0x10000u;
    long same = 0, moved = 0, other = 0;
    int tested = 0, shape = 0;
    for (int k = 0; k < NS; k++) {
        if (S[k].start) continue;
        tested++;
        memcpy(TMP, S[k].ls0, SPU_LS_SIZE);
        const uint32_t cur = be32(TMP + 0x7B5C), lim = be32(TMP + 0x7B60);
        wbe32(TMP + 0x7B5C, cur + D);
        wbe32(TMP + 0x7B60, lim + D);
        s_rel_lo = cur + D; s_rel_hi = lim + D; s_rel_d = D;
        s_fail = 0;
        clear_out();
        run_slot(&S[k], S[k].gpr0, TMP, 1);
        s_rel_lo = s_rel_hi = s_rel_d = 0;
        int o = 0;
        for (int i = 0; i < S[k].ndma; i++) {
            const dma_t* d = &S[k].dma[i];
            if ((d->cmd & 0xF0u) != 0x20u) continue;
            if (o >= s_nout || s_out[o].size != d->size ||
                (s_out[o].ea != d->ea && s_out[o].ea != d->ea + D)) { shape++; break; }
            for (uint32_t w = 0; w + 4 <= d->size; w += 4) {
                const uint32_t a = be32(d->data + w), b = be32(s_out[o].data + w);
                if (a == b) same++;
                else if (b == a + D) moved++;
                else other++;
            }
            o++;
        }
        if (o != s_nout) shape++;
    }
    printf("(iii) relocation by 0x%X on %d slots: PUT words equal %ld, moved by the delta %ld, other %ld; streams of another shape %d%s%s\n",
           D, tested, same, moved, other, shape, s_fail ? "; last error: " : "", s_fail ? s_why : "");
    return other != 0 || shape != 0;
}

/* ---- (iv) guest image as a byte map ---- */
typedef struct { uint32_t* key; uint8_t* val; uint32_t cap, n; } map_t;
static void map_put(map_t* m, uint32_t a, uint8_t v)
{
    if (2 * (m->n + 1) > m->cap) {
        map_t o = *m;
        m->cap = o.cap ? o.cap * 2 : 1u << 16;
        m->key = malloc(m->cap * 4u); m->val = malloc(m->cap); m->n = 0;
        memset(m->key, 0xFF, m->cap * 4u);
        for (uint32_t i = 0; i < o.cap; i++) if (o.key[i] != 0xFFFFFFFFu) map_put(m, o.key[i], o.val[i]);
        free(o.key); free(o.val);
    }
    uint32_t h = (a * 2654435761u) & (m->cap - 1);
    while (m->key[h] != 0xFFFFFFFFu && m->key[h] != a) h = (h + 1) & (m->cap - 1);
    if (m->key[h] == 0xFFFFFFFFu) { m->key[h] = a; m->n++; }
    m->val[h] = v;
}
static int map_get(const map_t* m, uint32_t a, uint8_t* v)
{
    uint32_t h = (a * 2654435761u) & (m->cap - 1);
    while (m->key[h] != 0xFFFFFFFFu) {
        if (m->key[h] == a) { *v = m->val[h]; return 1; }
        h = (h + 1) & (m->cap - 1);
    }
    return 0;
}
static void map_free(map_t* m) { free(m->key); free(m->val); memset(m, 0, sizeof *m); }
static int map_eq(const map_t* a, const map_t* b, uint32_t* where)
{
    if (a->n != b->n) { *where = 0; return 0; }
    for (uint32_t i = 0; i < a->cap; i++) {
        uint8_t v;
        if (a->key[i] != 0xFFFFFFFFu && (!map_get(b, a->key[i], &v) || v != a->val[i])) { *where = a->key[i]; return 0; }
    }
    return 1;
}

static int check_split(void)
{
    int bad = 0, chains = 0;
    for (int j = 0; j < NS; j++) {
        if (!S[j].start) continue;
        int e = j + 1;
        while (e < NS && S[e].chain == j) e++;
        const int n = e - j;
        if (n < 4) continue;
        chains++;
        /* serial image: the captured PUTs in order */
        map_t ser = { 0 };
        for (int k = j; k < e; k++)
            for (int i = 0; i < S[k].ndma; i++)
                if ((S[k].dma[i].cmd & 0xF0u) == 0x20u)
                    for (uint32_t b = 0; b < S[k].dma[i].size; b++) map_put(&ser, S[k].dma[i].ea + b, S[k].dma[i].data[b]);
        const uint32_t lim = be32(S[j].ls1 + 0x7B60);
        for (int N = 1; N <= 3; N++) {
            map_t par = { 0 };
            uint32_t cursor = be32(S[j].ls1 + 0x7B5C);   /* the stitched arena cursor */
            int fail = 0;
            /* worker 0 owns the chain's first slot; the rest split evenly */
            for (int w = 0; w < N && !fail; w++) {
                const int a = w == 0 ? j : j + 1 + (n - 1) * (w - 1) / (N - 1 ? N - 1 : 1);
                const int b = w == 0 ? (N == 1 ? e : j + 1) : j + 1 + (n - 1) * w / (N - 1);
                /* each worker from the chain's state after its first slot, its
                 * own arena starting where that slot left the cursor */
                ls_after(j, BASE);
                const uint32_t mine = be32(BASE + 0x7B5C);
                clear_out();
                for (int k = a; k < b && !fail; k++) {
                    s_fail = 0;
                    if (k == j) run_slot(&S[k], S[k].gpr0, S[k].ls0, 1);
                    else {
                        synth(k, BASE, s_variant == 1 ? 0x7B00 : s_variant == 2 ? 0x7000 : 0,
                              s_variant == 1 ? 0x7C00 : s_variant == 2 ? 0x8000 : 0);
                        wbe32(TMP + 0x7B5C, be32(BASE + 0x7B5C));
                        wbe32(TMP + 0x7B60, be32(BASE + 0x7B60));
                        run_slot(&S[k], S[k].gpr0, TMP, 1);
                    }
                    if (s_fail) { fail = 1; printf("  (iv) N=%d slot %u: %s\n", N, S[k].seq, s_why); }
                    memcpy(BASE, LS, SPU_LS_SIZE);
                }
                const uint32_t end = be32(BASE + 0x7B5C);
                const uint32_t d = cursor - mine;   /* relocation for this worker's arena */
                if (cursor + (end - mine) > lim) { fail = 1; printf("  (iv) N=%d worker %d overflows the arena: serial fallback\n", N, w); }
                for (int i = 0; i < s_nout; i++) {
                    const put_t* q = &s_out[i];
                    const int in = q->ea - mine < end - mine;
                    for (uint32_t b2 = 0; b2 + 4 <= q->size; b2 += 4) {
                        const uint32_t v = be32(q->data + b2);
                        if (v - mine < end - mine) wbe32(q->data + b2, v + d);
                    }
                    for (uint32_t b2 = 0; b2 < q->size; b2++) map_put(&par, (in ? q->ea + d : q->ea) + b2, q->data[b2]);
                }
                cursor += end - mine;
            }
            uint32_t where = 0;
            const int ok = !fail && map_eq(&ser, &par, &where);
            bad += !ok;
            printf("  (iv) chain at slot %u, %d slots, N=%d: %s", S[j].seq, n, N, ok ? "identical" : "DIFFERS");
            if (!ok && !fail) printf(" (serial %u bytes, split %u, first difference 0x%08X)", ser.n, par.n, where);
            printf("\n");
            map_free(&par);
        }
        map_free(&ser);
    }
    printf("(iv) split N=1..3: %d chains, %d results differ\n", chains, bad);
    return bad;
}

/* (vi) is the LS cache 0x13D80-0x17000 only an input cache? Job k from its own
 * start but with that region as the chain start had it (cold), unmatched GETs
 * served from the chain's captured GETs; PUTs compared as a byte image. */
static int check_cold(void)
{
    int tested = 0, okA = 0, okB = 0, miss = 0, extra = 0, shown = 0;
    for (int k = 0; k < NS; k++) {
        if (S[k].start || S[k].chain < 0) continue;
        tested++;
        map_t ser = { 0 };
        for (int i = 0; i < S[k].ndma; i++)
            if ((S[k].dma[i].cmd & 0xF0u) == 0x20u)
                for (uint32_t b = 0; b < S[k].dma[i].size; b++) map_put(&ser, S[k].dma[i].ea + b, S[k].dma[i].data[b]);
        int e = k; while (e + 1 < NS && S[e + 1].chain == S[k].chain) e++;
        for (int v = 0; v < 2; v++) {
            if (v == 0) { memcpy(TMP, S[k].ls0, SPU_LS_SIZE); memcpy(TMP + 0x13D80, S[S[k].chain].ls0 + 0x13D80, 0x17000 - 0x13D80); }
            else { ls_after(S[k].chain, BASE); synth(k, BASE, 0, 0); memcpy(TMP + 0x13D80, S[S[k].chain].ls0 + 0x13D80, 0x17000 - 0x13D80); }
            s_fail = 0; s_glo = S[k].chain; s_ghi = e; s_gmiss = 0;
            clear_out();
            run_slot(&S[k], S[k].gpr0, TMP, 1);
            s_glo = s_ghi = -1;
            map_t par = { 0 };
            for (int i = 0; i < s_nout; i++) for (uint32_t b = 0; b < s_out[i].size; b++) map_put(&par, s_out[i].ea + b, s_out[i].data[b]);
            uint32_t where = 0;
            const int ok = !s_fail && !s_gmiss && map_eq(&ser, &par, &where) && !memcmp(s_r3._u32, S[k].gpr1[3]._u32, 16);
            if (v == 0) { okA += ok; miss += s_gmiss; extra += s_mism; } else okB += ok;
            if (!ok && (v == 0 ? shown++ < 14 : shown < 3 && ++shown))
                printf("  (vi) slot %u (+%d) variant %c: %s%s gets unserved %d, off-order %d, PUT bytes %u vs %u, first diff 0x%08X, r3 %s\n",
                       S[k].seq, k - S[k].chain, 'A' + v, s_fail ? "fail: " : "", s_fail ? s_why : "", s_gmiss, s_mism,
                       ser.n, par.n, where, memcmp(s_r3._u32, S[k].gpr1[3]._u32, 16) ? "differs" : "same");
            if (!ok && v == 0 && !s_mism && shown <= 6) {
                int o = 0, nd = 0, nw = 0;
                for (int i = 0; i < S[k].ndma; i++) {
                    const dma_t* d = &S[k].dma[i];
                    if ((d->cmd & 0xF0u) != 0x20u) continue;
                    for (uint32_t w = 0; w + 4 <= d->size; w += 4, nw++)
                        if (be32(d->data + w) != be32(s_out[o].data + w) && nd++ < 10)
                            printf("     put %d %08X+%X: %08X cold %08X\n", o, d->ea, w, be32(d->data + w), be32(s_out[o].data + w));
                    o++;
                }
                printf("     %d of %d words differ\n", nd, nw);
            }
            map_free(&par);
        }
        map_free(&ser);
    }
    printf("(vi) cold cache: %d jobs; A (own start, cache region cold) %d identical, B (after the chain first job + own fetch, cache cold) %d identical; unserved GETs %d, off-order transfers %d\n",
           tested, okA, okB, miss, extra);
    return okA != tested;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, 0, _IONBF, 0);
    if (argc < 2) { fprintf(stderr, "usage: %s gcc_cap.bin\n", argv[0]); return 2; }
    IMG(spu_recomp_register)();
    r1_native_jobs_init();
    if (!load(argv[1])) { fprintf(stderr, "no slots in %s\n", argv[1]); return 2; }
    int chains = 0, xf = 0;
    for (int i = 0; i < NS; i++) { chains += S[i].start != 0; xf += S[i].ndma + S[i].npre; }
    printf("%d slots in %d chains (%d transfers), R1_NATIVE_JOBS=%llx\n", NS, chains, xf, (unsigned long long)g_r1_native_jobs);
    for (int i = 0; i < NS && i < 12; i++)
        printf("  slot %u%s: cursor %08X limit %08X rec 7BB0 %08X %08X %08X %08X, %d+%d transfers\n", S[i].seq,
               S[i].start ? " start" : "", be32(S[i].ls0 + 0x7B5C), be32(S[i].ls0 + 0x7B60), be32(S[i].ls0 + 0x7BB0),
               be32(S[i].ls0 + 0x7BB4), be32(S[i].ls0 + 0x7BB8), be32(S[i].ls0 + 0x7BBC), S[i].npre, S[i].ndma);
    int fails = check_serial();
    if (fails) { printf("serial replay differs: stopping\n"); return 1; }
    if (getenv("R1GC_ONLY6")) { fails = check_cold(); printf("gcc split: (vi) %s\n", fails ? "FAILED" : "identical"); return fails != 0; }
    fails += check_independent();
    if (getenv("R1GC_CARRIED"))
        for (int k = 0, n = 0; k < NS && n < atoi(getenv("R1GC_CARRIED")); k++)
            if (S[k].chain >= 0 && k - S[k].chain >= 2) { carried(k); n++; }
    fails += check_pair();
    fails += check_reloc();
    fails += check_split();
    printf(fails ? "gcc split: %d FAILED\n" : "gcc split: all identical\n", fails);
    return fails != 0;
}
