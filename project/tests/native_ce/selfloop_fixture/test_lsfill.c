/* RFOM_LS_FILL differential (tools/r1_ls_fill.py, r1_ls_fill.h): every patched 16-byte fill loop of
 * the eC400 relift, lifted text vs patched text, from the same random registers and local store
 * (counts from 16 up, pointers near the LS wrap and misaligned). Registers and the whole local store
 * must match byte for byte. "off" = RFOM_LS_FILL=0 (fast path declines). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"

int g_spu_ls_watch_n;
void spu_ls_watch_slow(uint32_t lsa, int is_write, const uint8_t* p, uint32_t pc, uint32_t lr)
{ (void)lsa; (void)is_write; (void)p; (void)pc; (void)lr; abort(); }

#include "r1_ls_fill.h"
typedef struct { const char* name; void (*orig)(spu_context*); void (*fast)(spu_context*); int gt15, c, p, v; } lf_case;
#include "lsfill.inc"

#define LS_SIZE (256u * 1024u)
static uint8_t ls_a[LS_SIZE], ls_b[LS_SIZE], ls0[LS_SIZE];
static spu_context ca, cb;
static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 16); }

int main(int argc, char** argv)
{
    const int off = argc > 1 && !strcmp(argv[1], "off");
    if (off) _putenv("RFOM_LS_FILL=0"); else _putenv("RFOM_LS_FILL=");
    for (uint32_t i = 0; i < LS_SIZE; i++) ls0[i] = (uint8_t)rnd();
    { /* settle the LS write-diagnostic gate as the game's first store does, then: the fast path must
         engage (or decline when off): 64 bytes -> 3 quadwords native, 16 left */
        memset(&ca, 0, sizeof ca); ca.ls = ls_a;
        u128 c, p, v;
        memset(&v, 0, sizeof v);
        spu_ls_write128(&ca, 0, v);
        for (int w = 0; w < 4; w++) { c._u32[w] = 64; p._u32[w] = 0x100; }
        r1_ls_fill_ne(&ca, &c, &p, &v);
        if (c._u32[0] != (off ? 64u : 16u)) { printf("fast path %s\n", off ? "ran while off" : "did not run"); return 1; }
    }
    const int ncase = (int)(sizeof lf_cases / sizeof lf_cases[0]);
    int bad = 0, runs = 0;
    for (int k = 0; k < ncase; k++) {
        const lf_case* t = &lf_cases[k];
        for (int s = 0; s < 120; s++) {
            memset(&ca, 0, sizeof ca);
            ca.ls = ls_a;
            for (int r = 0; r < 128; r++) for (int w = 0; w < 4; w++) ca.gpr[r]._u32[w] = rnd();
            uint32_t cnt = t->gt15 ? 16u + rnd() % 6000u : 16u * (1u + rnd() % 400u);
            if (s % 6 == 0) cnt = t->gt15 ? 16u + rnd() % 32u : 16u * (1u + rnd() % 2u);
            ca.gpr[t->c]._u32[0] = cnt;
            ca.gpr[t->p]._u32[0] = (s % 4 == 0) ? LS_SIZE - 16u * (rnd() % 64u) + (rnd() & 15u) : rnd();
            if (s % 3 == 0) memset(&ca.gpr[t->v], 0, 16);
            memcpy(ls_a, ls0, LS_SIZE); memcpy(ls_b, ls0, LS_SIZE);
            cb = ca; cb.ls = ls_b;
            t->orig(&ca);
            t->fast(&cb);
            runs++;
            if (memcmp(ca.gpr, cb.gpr, sizeof ca.gpr) || memcmp(ls_a, ls_b, LS_SIZE)) {
                if (bad++ < 8) printf("MISMATCH %s seed %d count %u\n", t->name, s, cnt);
            }
        }
    }
    printf("r1_ls_fill%s: %d loops, %d runs, %d mismatches\n", off ? " (off)" : "", ncase, runs, bad);
    return bad != 0;
}
