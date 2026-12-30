/* Self-loop guard for CE plain relifts (tools/spu_selfloop_ce.py).
 *
 * A lifted function about to branch to its own entry `e` through the drain
 * loop may jump back to its top instead only when the drain step (spu_hop),
 * the pending-interrupt check after it and spu_indirect_branch would do
 * nothing but call this same function (CE 3d6585f8: spu_context.h spu_hop,
 * spu_drain.c spu_drain_call, spu_channels.c spu_indirect_branch):
 *   - direct transfers on (PS3_SPU_DIRECT, no per-step diagnostics: lockstep,
 *     slow hop, pm-flow capture), not the run's first step;
 *   - no interrupt pending with interrupts enabled, no iret restore armed;
 *   - no stack-reset entry registered, e not in the hint table;
 *   - e is neither the innermost drain's return pc nor the link register;
 *   - not the resolver-only image; e in the task region below the job return
 *     slot (the tool also skips 0xA00 and 0x4A40);
 *   - no resident task (R1 registers no taskset ELF/entry, so the resolver's
 *     taskset bookkeeping is a no-op);
 *   - not a WWS job entry (policy module, r0 = 0x2AA0: the resolver counts it
 *     and R1's job-begin hook fires);
 *   - the resolver's lookup gives this function without changing reloc_delta.
 * What spu_hop records per step (steps, dbg_recent) is kept. */
#ifndef CE_SPU_SELFLOOP_H
#define CE_SPU_SELFLOOP_H
#include "spu_context.h"

extern volatile int g_spu_selfloop_ce;   /* -1 unread, 0 off, 1 on (SPU_SELFLOOP) */
int spu_selfloop_ce_init(void);
extern void (*spu_lifted_lookup(const spu_context* ctx, uint32_t lsa))(spu_context*);

static inline int spu_sl_ok(spu_context* ctx, uint32_t raw, uint32_t e, void (*self)(spu_context*))
{
    if ((raw & SPU_LS_MASK) != e) return 0;
    int on = g_spu_selfloop_ce;
    if (__builtin_expect(on < 0, 0)) on = spu_selfloop_ce_init();
    if (!on) return 0;
    if (!(g_spu_direct > 0) || !ctx->steps) return 0;
    if (g_spu_hop_slow != 0 || g_yz_lockstep_on != 0 || g_pm_flow_ctx == (void*)ctx) return 0;
    if (ctx->int_enable && ((ctx->event_status & ctx->event_mask) || ctx->irq_saved)) return 0;
    if (__atomic_load_n(&g_spu_stack_reset_count, __ATOMIC_ACQUIRE) != 0 ||
        g_spu_stack_reset_hint[(e >> 2) & 1023u]) return 0;
    const uint32_t lr = ctx->gpr[0]._u32[0] & SPU_LS_MASK;
    if (e == (ctx->drain_ret_pc & SPU_LS_MASK) || e == lr) return 0;
    if (ctx->image_id == SPU_RESOLVER_ONLY_IMAGE_ID || ctx->resident_task) return 0;
    if (ctx->policy_mode && e >= 0x4000u && e < 0x3E000u && lr == 0x2AA0u) return 0;
    const int32_t rd = ctx->reloc_delta;
    if (spu_lifted_lookup(ctx, e) != self || ctx->reloc_delta != rd) { ctx->reloc_delta = rd; return 0; }
    ctx->pc = e;
    ctx->dbg_recent[ctx->dbg_recent_n++ & 31] = e;
    ctx->steps++;
    return 1;
}
#endif
