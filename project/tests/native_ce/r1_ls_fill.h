/* RFOM_LS_FILL: native fast path for the sound-mixer job's 16-byte local-store fill loops
 * (jobmod_d9df1fae6681_eC400, allocators 0x71F8 / 0x7568: zero the new block one quadword at a time).
 * tools/r1_ls_fill.py puts a call in front of each loop body. The call does every iteration but the last
 * (same stores, same register lanes); the lifted body then runs the last one, so the loop's own test
 * ends it with the original final state. Anything unusual (odd count, too short, an LS write diagnostic armed) is left
 * to the lifted loop. RFOM_LS_FILL=0 = lifted loop only. */
#pragma once
#include <stdlib.h>
#include <string.h>

/* Leave the stores to the lifted loop while an LS write diagnostic is armed (watch / SMC probes). */
#if defined(SPU_LS_PROBES)
#  if SPU_LS_PROBES
#    define R1_LS_FILL_DIAG() (g_spu_ls_wdiag != 0)
#  else
#    define R1_LS_FILL_DIAG() 0
#  endif
#elif defined(SPU_LS_DBG)
#  define R1_LS_FILL_DIAG() SPU_LS_DBG()
#else
#  define R1_LS_FILL_DIAG() 0
#endif

static int r1_ls_fill_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_LS_FILL"); on = !(e && e[0] == '0'); }
    return on;
}

/* n quadwords of v at p, p += 16 (LS wraps), as spu_ls_write128 stores them. */
static inline void r1_ls_fill_n(spu_context* ctx, uint32_t p, u128 v, uint32_t n)
{
    uint8_t q[16];
    for (int i = 0; i < 4; i++) {
        uint32_t w = v._u32[i];
        q[i * 4] = (uint8_t)(w >> 24); q[i * 4 + 1] = (uint8_t)(w >> 16);
        q[i * 4 + 2] = (uint8_t)(w >> 8); q[i * 4 + 3] = (uint8_t)w;
    }
    for (uint32_t i = 0; i < n; i++)
        memcpy(&ctx->ls[(p + 16u * i) & SPU_LS_MASK & ~0xFu], q, 16);
}

static inline void r1_ls_fill_lanes(u128* c, u128* p, uint32_t k)
{
    for (int i = 0; i < 4; i++) { c->_u32[i] -= 16u * k; p->_u32[i] += 16u * k; }
}

/* do { c -= 16; [p] = v; p += 16; } while (c != 0)   (loc_72F8 shape) */
static inline void r1_ls_fill_ne(spu_context* ctx, u128* c, u128* p, const u128* v)
{
    const uint32_t x = c->_u32[0];
    if (!r1_ls_fill_on() || R1_LS_FILL_DIAG() || (x & 15u) || x < 32u) return;
    const uint32_t k = x / 16u - 1u;
    r1_ls_fill_n(ctx, p->_u32[0], *v, k);
    r1_ls_fill_lanes(c, p, k);
}

/* do { c -= 16; [p] = v; p += 16; t = c > 15; } while (t)   (loc_7378 shape) */
static inline void r1_ls_fill_gt15(spu_context* ctx, u128* c, u128* p, const u128* v)
{
    const uint32_t x = c->_u32[0];
    if (!r1_ls_fill_on() || R1_LS_FILL_DIAG() || x < 32u) return;
    const uint32_t k = x / 16u - 1u;
    r1_ls_fill_n(ctx, p->_u32[0], *v, k);
    r1_ls_fill_lanes(c, p, k);
}
