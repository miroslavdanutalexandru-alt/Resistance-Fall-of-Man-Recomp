/* test_r1_native_draw: RFOM_NATIVE_SHADOW tie main regeneration vs the executable spec (tie_emit.py).
 * test_r1_tie_data.h (gen_r1_tie_fixture.py) holds the spec's synthetic scene and the exact FIFO it emits. The
 * fixture writes that FIFO as the "game" output and runs the real span hooks: the shadow must accept it, and
 * must reject a one-word change, an inserted JUMP, a stale context cache and a wrap. With the env off the hooks
 * must do nothing. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" uint8_t* vm_base;
uint8_t* vm_base = nullptr;
#include "../../rfom_native_draw.cpp"
#include "test_r1_tie_data.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static void w32(uint32_t ea, uint32_t v) { *(uint32_t*)(vm_base + ea) = _byteswap_ulong(v); }
static const uint32_t FIFO = 0x200000, TIE = 0xA9F00;

static void load(void)
{
    memset(vm_base, 0, 0x800000);
    for (const auto& r : kMem) memcpy(vm_base + r.ea, r.p, r.n);
}
/* one dispatcher call: the "game" writes words[] at FIFO + off */
static void span(const uint32_t* words, uint32_t n, uint32_t off = 0, uint32_t end_override = 0)
{
    const uint32_t t = r1_native_span_begin(0x28, TIE, kTieRecords, kTieCount, FIFO + off);
    for (uint32_t i = 0; i < n; i++) w32(FIFO + off + 4 * i, words[i]);
    r1_native_span_end(t, end_override ? end_override : FIFO + off + 4 * n);
}

int main(int argc, char** argv)
{
    const int on = argc > 1 && atoi(argv[1]);
    vm_base = (uint8_t*)VirtualAlloc(nullptr, 0x10300000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!vm_base) return 2;
    const uint32_t n = (uint32_t)(sizeof kTieWords / sizeof kTieWords[0]);
    static uint32_t buf[4096];

    load();
    rfom_native_reset();
    span(kTieWords, n);                                         /* 1: exact */
    if (!on) {
        CHECK(sh_checked == 0 && s_nrows == 0, "env off but census ran (%llu, %u)", (unsigned long long)sh_checked, s_nrows);
        printf("%s\n", fails ? "FAILED" : "native draw off: OK");
        return fails ? 1 : 0;
    }
    CHECK(sh_checked == 1 && sh_ok == 1, "exact FIFO not accepted: checked %llu ok %llu reason diff %llu len %llu flow %llu fault %llu",
          (unsigned long long)sh_checked, (unsigned long long)sh_ok, (unsigned long long)sh_reason[0], (unsigned long long)sh_reason[1],
          (unsigned long long)sh_reason[2], (unsigned long long)sh_reason[3]);
    if (s_nrej) printf("  first reject: word %u exp %08X act %08X len %u/%u\n", s_rej[0].word, s_rej[0].exp, s_rej[0].act, s_rej[0].len_e, s_rej[0].len_a);
    CHECK(sh_draws == 3 && sh_wild == 6, "draws %llu wild %llu", (unsigned long long)sh_draws, (unsigned long long)sh_wild);

    memcpy(buf, kTieWords, n * 4);                              /* 2: one non-wildcard word differs */
    const uint32_t flip = n - 1;               /* data word of the final 0x1738 */
    buf[flip] ^= 1;
    load(); span(buf, n, 0x10000);
    CHECK(sh_rej == 1 && sh_reason[0] == 1 && s_rej[0].word == flip, "1-word diff: rej %llu diff %llu word %u",
          (unsigned long long)sh_rej, (unsigned long long)sh_reason[0], s_nrej ? s_rej[0].word : 0);

    buf[0] = 0x20000000u | 0x1000; memcpy(buf + 1, kTieWords, n * 4);   /* on a header boundary */
    load(); span(buf, n + 1, 0x20000);                          /* 3: JUMP inside the span */
    CHECK(sh_reason[2] == 1, "jump not rejected as flow (%llu)", (unsigned long long)sh_reason[2]);

    load(); w32(kTieCtx + 0x18, 0x80001000);                    /* 4: stale IB cache -> the game skipped 0x181C */
    span(kTieWords, n, 0x30000);
    CHECK(sh_reason[0] + sh_reason[1] == 2, "wrong ctx accepted");

    load(); span(kTieWords, n, 0x40000, FIFO);                  /* 5: put went backwards (wrap) */
    CHECK(sh_reason[5] == 1, "wrap not rejected (%llu)", (unsigned long long)sh_reason[5]);

    load(); span(kTieWords, n, 0x50000);                        /* 6: still exact after rejects */
    CHECK(sh_ok == 2 && sh_checked == 6, "ok %llu checked %llu", (unsigned long long)sh_ok, (unsigned long long)sh_checked);

    {   /* 7: moby-style span: two CALLs into one subroutine (IO offset + ioBase), counted, not a flow reject */
        const uint32_t sub = 0x300000, io = 0x200000;
        w32(0x102A8984 + 4, io);
        const uint32_t sw[] = { 0x41808, 5, 0x41824, 0x0F000000u, 0x41808, 0, 0x00020000u };
        for (uint32_t i = 0; i < 7; i++) w32(sub + 4 * i, sw[i]);
        const uint32_t call = ((sub - io) & 0x7FFFFFFFu) | 2, main_w[] = { call, call };
        const uint32_t t = r1_native_span_begin(0x10, 0x8DF44, 0, 0, FIFO + 0x60000);
        for (uint32_t i = 0; i < 2; i++) w32(FIFO + 0x60000 + 4 * i, main_w[i]);
        r1_native_span_end(t, FIFO + 0x60000 + 8);
        const Row* m = nullptr;
        for (unsigned i = 0; i < s_nrows; i++) if (s_rows[i].bucket == 0x10) m = &s_rows[i];
        CHECK(m && m->subcalls == 2 && m->begins == 2 && m->indices == 32 && m->flow == 0 && m->bad == 0,
              "CALL span: subcalls %llu begins %llu idx %llu flow %llu bad %llu", m ? (unsigned long long)m->subcalls : 0,
              m ? (unsigned long long)m->begins : 0, m ? (unsigned long long)m->indices : 0, m ? (unsigned long long)m->flow : 0,
              m ? (unsigned long long)m->bad : 0);
    }
    rfom_native_dump(stdout, 1, nullptr);
    CHECK(s_nrows == 2 && s_rows[0].calls == 6 && s_rows[0].begins >= 4 * 3, "census row: %u rows, %llu calls, %llu begins",
          s_nrows, (unsigned long long)(s_nrows ? s_rows[0].calls : 0), (unsigned long long)(s_nrows ? s_rows[0].begins : 0));
    printf("%s (%u words per tie span)\n", fails ? "FAILED" : "native draw shadow: OK", n);
    return fails ? 1 : 0;
}
