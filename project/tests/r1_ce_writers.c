#include "../../ps3recomp/runtime/spu/spu_dma.h"
#include "spu_helpers.h"
#include "gcm_row_copy.h"

uint32_t g_ww_lo, g_ww_hi;
int g_resv_store_active;
void ps3_ww_report_inline(uint32_t a, uint64_t v, int n) { (void)a; (void)v; (void)n; }
void ppu_resv_break_store(uint64_t ea) { (void)ea; }

extern SPU_THREAD_LOCAL int g_spu_dry_put;
void spu_wrch(spu_context*, uint32_t, u128);
extern uint8_t g_vm_page_bitmap[65536 / 8];
extern void (*g_spu_put_hook)(uint32_t, uint32_t);
static spu_context ctx;
static unsigned notices;
static void observe(uint32_t ea, uint32_t n) { (void)ea; (void)n; ++notices; }

static unsigned atomic_command(unsigned kind)
{
    return kind == 5 ? MFC_PUTLLC_CMD : kind == 6 ? MFC_PUTLLUC_CMD : MFC_PUTQLLUC_CMD;
}

int exercise_atomic_no_write(unsigned kind)
{
    const uint32_t dst = 0x10000;
    const uint64_t before = r1_ce_mapping_epoch();
    uint8_t original[130];
    memcpy(original, vm_base + dst - 1, sizeof original);
    ctx.image_id = -1;
    ctx.mfc_eal = dst;
    ctx.mfc_lsa = 0x2000;
    uint8_t* ls = ctx.ls + ctx.mfc_lsa;
    memset(ls, 0x38, 128);
    g_spu_dry_put = 1;
    spu_wrch(&ctx, MFC_Cmd, spu_splat_u32(atomic_command(kind)));
    const unsigned dry_status = ctx.atomic_stat;
    memset(ls, 0, 128);
    spu_wrch(&ctx, MFC_Cmd, spu_splat_u32(MFC_GETLLAR_CMD));
    g_spu_dry_put = 0;
    if (dry_status != (kind == 5 ? 0 : 2) || ctx.atomic_stat != 4 || ls[0] != 0x38 ||
        before != r1_ce_mapping_epoch() || memcmp(original, vm_base + dst - 1, sizeof original)) return 0;
    ctx.resv_valid = 0;
    spu_wrch(&ctx, MFC_Cmd, spu_splat_u32(MFC_PUTLLC_CMD));
    return ctx.atomic_stat == 1 && !ctx.resv_valid && before == r1_ce_mapping_epoch() &&
           !memcmp(original, vm_base + dst - 1, sizeof original);
}

static int atomic_writer(unsigned kind, uint32_t dst, uint64_t before)
{
    static spu_context peer;
    uint8_t original[130];
    memcpy(original, vm_base + dst - 1, sizeof original);
    spu_context_init(&peer, 1);
    peer.image_id = -1;
    peer.mfc_eal = dst;
    peer.mfc_lsa = 0x2000;
    uint8_t* ls = ctx.ls + ctx.mfc_lsa;
    spu_wrch(&peer, MFC_Cmd, spu_splat_u32(MFC_GETLLAR_CMD));
    spu_wrch(&ctx, MFC_Cmd, spu_splat_u32(MFC_GETLLAR_CMD));
    if (!peer.resv_valid || !ctx.resv_valid || ctx.atomic_stat != 4 ||
        memcmp(ls, original + 1, 128) || before != r1_ce_mapping_epoch() ||
        memcmp(original, vm_base + dst - 1, sizeof original)) return 0;
    peer.event_status = 0;
    if (kind != 7) memset(ls, 0x42, 128);
    spu_wrch(&ctx, MFC_Cmd, spu_splat_u32(atomic_command(kind)));
    const uint64_t committed = r1_ce_mapping_epoch();
    int ok = ctx.atomic_stat == (kind == 5 ? 0 : 2) && !ctx.resv_valid &&
                   !peer.resv_valid && (peer.event_status & SPU_EVENT_LR) &&
                   !memcmp(vm_base + dst, ls, 128) &&
                   vm_base[dst - 1] == original[0] && vm_base[dst + 128] == original[129];
    memset(peer.ls + peer.mfc_lsa, 0xee, 128);
    spu_wrch(&peer, MFC_Cmd, spu_splat_u32(MFC_PUTLLC_CMD));
    ok = ok && peer.atomic_stat == 1 && committed == r1_ce_mapping_epoch() &&
         !memcmp(vm_base + dst, ls, 128);
    spu_coh_unregister(&peer);
    spu_coh_unregister(&ctx);
    spu_mfc_release(&peer);
    spu_mfc_release(&ctx);
    return ok;
}

int exercise_writer(unsigned kind)
{
    const uint32_t dst = 0x10000, src = 0x10100;
    const uint64_t before = r1_ce_mapping_epoch();
    if (!before) return 0;
    if (kind == 0) {
        vm_write32(dst, 0x12345678);
        return !memcmp(vm_base + dst, "\x12\x34\x56\x78", 4);
    }
    if (kind == 1) {
        spu_context_init(&ctx, 0);
        memset(g_vm_page_bitmap, 0xff, 65536 / 8);
        memset(ctx.ls + 0x1000, 0x57, 16);
        g_spu_put_hook = observe;
        g_spu_dry_put = 1;
        int rc = mfc_do_transfer(&ctx, 0x1000, dst, 16, 0x20);
        g_spu_dry_put = 0;
        if (rc || notices != 1 || vm_base[dst] != 0x12 ||
            mfc_do_transfer(&ctx, SPU_LS_SIZE - 16, dst, 32, 0x20) != -1 ||
            notices != 1 || vm_base[dst] != 0x12 || before != r1_ce_mapping_epoch()) return 0;
        return !mfc_do_transfer(&ctx, 0x1000, dst, 16, 0x20) &&
               !memcmp(vm_base + dst, ctx.ls + 0x1000, 16);
    }
    if (kind == 3 || kind == 4) {
        const uint8_t zeros[256] = {0};
        uint8_t original[258];
        memcpy(original, vm_base + dst - 1, sizeof original);
        if ((memcmp(original + 1, zeros, sizeof zeros) == 0) != (kind == 4)) return 0;
        ctx.mfc_tag = 5;
        ctx.list_stall_mask = 1u << ctx.mfc_tag;
        int stalled = mfc_do_transfer(&ctx, 0, dst, 256, MFC_SDCRZ_CMD);
        ctx.list_stall_mask = 0;
        if (stalled != -1 || mfc_do_transfer(&ctx, 0, dst + 1, 128, MFC_SDCRZ_CMD) != -1 ||
            before != r1_ce_mapping_epoch() ||
            memcmp(original, vm_base + dst - 1, sizeof original)) return 0;
        return !mfc_do_transfer(&ctx, 0, dst, 256, MFC_SDCRZ_CMD) &&
               !memcmp(vm_base + dst, zeros, sizeof zeros) &&
               vm_base[dst - 1] == original[0] && vm_base[dst + 256] == original[257];
    }
    if (kind >= 5) return atomic_writer(kind, dst, before);
    if (kind != 2) return 0;
    memset(vm_base + src, 0x76, 16);
    gcm_row_copy(dst, src, 0);
    if (before != r1_ce_mapping_epoch()) return 0;
    gcm_row_copy(dst, src, 16);
    return !memcmp(vm_base + dst, vm_base + src, 16);
}
