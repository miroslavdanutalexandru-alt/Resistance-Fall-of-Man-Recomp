/*
 * rfom_native_draw: R1 native-renderer adapter, census + SHADOW ONLY (never submits, never writes guest memory).
 *
 * The bucket dispatcher func_0006FEB0 is the one choke point for every tie / moby / shrub / chunk draw: per bucket
 * it calls a registered callback cb(records, count) (bctrl, LR 0x6FF5C) or groups records by fn = *(rec+0xC) and
 * calls fn(first, n) (LR 0x70038). Hooks around both calls (tools/hooks/game.json) give each call's
 * (bucket, callback, records, count) and the RSX FIFO span [gcm.current before, after) the callback wrote.
 * RE: D:\Games\tmp\audit\docs\R1_NATIVE_ADAPTER.md (57f336aa), executable spec r1_native\tie_emit.py.
 *
 * RFOM_DRAWCENSUS=1: per (bucket, callback): calls, records, host CPU time of the callback (the PPU producer
 *   cost), FIFO bytes, BEGIN count and indices/vertices drawn, decoded from the span; printed in the benchmark
 *   summary and every span written to <run>\drawcensus.bin (record layout: r1_census_rec below).
 * RFOM_NATIVE_SHADOW=1 (implies the census): for tie main 0xA9F00 (bucket 0x28) regenerate the exact FIFO words
 *   from the records, guest memory and the RSX context caches snapshotted before the call (VP +100, FP +0x60,
 *   IB +0x18, attrib mask +0x1C (u16), texture +0x20) and compare word by word with what the game wrote. The two
 *   POLYGON_OFFSET values (0x7E240, PPU float math) are wildcards, counted apart. Any difference, flow command
 *   (JUMP / CALL / RETURN), wrap or fault rejects the whole span (fail-closed); the first rejects are logged.
 * Both default 0: diagnostics for the native renderer, no effect on what is drawn.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" uint8_t* vm_base;

namespace {
inline uint32_t r32(uint32_t ea) { return _byteswap_ulong(*(const volatile uint32_t*)(vm_base + ea)); }
inline uint16_t r16(uint32_t ea) { return _byteswap_ushort(*(const volatile uint16_t*)(vm_base + ea)); }
inline uint8_t r8(uint32_t ea) { return *(const volatile uint8_t*)(vm_base + ea); }

const uint32_t TOC_PTR = 0x006B5868u;   /* PTR_DAT_006b5868: the tie pass's r30 base (Ghidra 0xA9F00) */
const uint32_t TIE_MAIN = 0x000A9F00u;
const uint32_t MAX_SPAN_WORDS = 1u << 20;

int s_census = -1, s_shadow = -1;
void init_env(void)
{
    if (s_census >= 0) return;
    const char* e = getenv("RFOM_NATIVE_SHADOW");
    s_shadow = e && atoi(e) != 0;
    e = getenv("RFOM_DRAWCENSUS");
    s_census = (e && atoi(e) != 0) || s_shadow;
}

struct Span { uint32_t bucket, callback, records, count, fifo0; LONG64 t0; uint32_t c_vp, c_fp, c_ib, c_mask, c_tex; int snap; };
thread_local Span t_stack[4];
thread_local unsigned t_depth = 0;

/* one record per span in drawcensus.bin */
#pragma pack(push, 1)
struct r1_census_rec {
    uint32_t frame; uint16_t seq; uint8_t bucket, flags;   /* flags: 1 parsed, 2 flow cmd, 4 wrap/too long, 8 fault,
                                                              0x10 shadow checked, 0x20 shadow accepted */
    uint32_t callback, records, count, fifo_begin, fifo_end;
    uint32_t cpu_ns, begins, indices, arrays;
};
#pragma pack(pop)

struct Row { uint32_t bucket, callback; uint64_t calls, records, ticks, bytes, begins, indices, arrays, flow, bad, subcalls; };
enum { NROW = 256 };
Row s_rows[NROW]; unsigned s_nrows = 0, s_lostrows = 0;
SRWLOCK s_lock = SRWLOCK_INIT;
r1_census_rec* s_recs = nullptr; size_t s_nrec = 0, s_caprec = 0, s_lostrec = 0;
uint32_t s_frame = 0; uint16_t s_seq = 0;
LONG64 s_freq = 0;
bool s_window = false;   /* between rfom_native_reset (benchmark start) and the dump */

/* shadow tallies */
uint64_t sh_checked = 0, sh_ok = 0, sh_rej = 0, sh_wild = 0, sh_draws = 0;
uint64_t sh_reason[6];   /* 0 diff, 1 length, 2 flow, 3 fault, 4 overflow, 5 wrap */
struct Rej { uint32_t frame, records, count, word, exp, act, len_e, len_a, reason; };
Rej s_rej[8]; unsigned s_nrej = 0;

LONG64 qpc(void) { LARGE_INTEGER v; QueryPerformanceCounter(&v); return v.QuadPart; }

/* ---------------- FIFO decode ---------------- */
struct Parse { uint32_t begins, indices, arrays, calls, subwords; int flow; };
/* CALL targets are IO offsets: the game writes ((EA - ioBase) & 0x7FFFFFFF) | 2 with ioBase at *(0x102A8984 + 4)
 * (moby 0x89D18 subroutines, 57f336aa). A CALLed buffer runs to its RETURN (0x00020000). */
const uint32_t IOBASE_CELL = 0x102A8984u + 4;
const uint32_t MAX_SUB_WORDS = 1u << 16;
/* p = host words (big-endian), n words; sub = inside a CALLed buffer (ends at RETURN, n = upper bound) */
int parse(const uint32_t* p, uint32_t n, Parse* out, int sub = 0)
{
    if (!sub) memset(out, 0, sizeof *out);
    for (uint32_t i = 0; i < n;) {
        const uint32_t h = _byteswap_ulong(p[i]);
        if (h == 0x00020000u) {
            if (sub) { out->subwords += i + 1; return 1; }
            out->flow = 1; return 0;
        }
        if ((h & 3u) == 2u && !sub) {   /* CALL: count the subroutine's draws, then continue after the CALL */
            const uint32_t ea = (h & 0x7FFFFFFCu) + r32(IOBASE_CELL);
            out->calls++;
            if (parse((const uint32_t*)(vm_base + ea), MAX_SUB_WORDS, out, 1) <= 0) { out->flow = 1; return 0; }
            i++;
            continue;
        }
        if ((h & 0xE0000003u) == 0x20000000u || (h & 3u) == 1u || (h & 3u) == 2u) { out->flow = 1; return 0; }
        const uint32_t cnt = (h >> 18) & 0x7FF, m = h & 0xFFFC, ni = h & 0x40000000u;
        if (i + 1 + cnt > n) return 0;
        for (uint32_t k = 0; k < cnt; k++) {
            const uint32_t mk = ni ? m : m + 4 * k, a = _byteswap_ulong(p[i + 1 + k]);
            if (mk == 0x1808 && a) out->begins++;
            else if (mk == 0x1824) out->indices += (a >> 24) + 1;
            else if (mk == 0x1814) out->arrays += (a >> 24) + 1;
        }
        i += 1 + cnt;
    }
    return sub ? 0 : 1;   /* a CALLed buffer must end in RETURN */
}

/* ---------------- tie main regeneration (tie_emit.py) ---------------- */
struct Emit {
    uint32_t* w; uint8_t* wild; uint32_t n, cap; int over;
    void put(uint32_t v) { if (n < cap) { w[n] = v; wild[n] = 0; n++; } else over = 1; }
    void any(void) { if (n < cap) { w[n] = 0; wild[n] = 1; n++; } else over = 1; }
};
struct TieCtx { uint32_t vp, fp, ib, mask, tex; };

void b6b80(Emit& e, uint32_t slot, uint32_t n, uint32_t src)
{
    for (uint32_t q = 0; q < (n >> 3); q++) {
        e.put(0x841EFC); e.put(slot);
        for (int i = 0; i < 32; i++) e.put(r32(src + 4 * i));
        slot += 8; src += 128;
    }
    const uint32_t r = n & 7;
    if (r) { e.put(((r << 20) + 0x40000) | 0x1EFC); e.put(slot); for (uint32_t i = 0; i < 4 * r; i++) e.put(r32(src + 4 * i)); }
}
void b6a00(Emit& e, uint32_t slot, uint32_t src)
{
    e.put(0x241EFC); e.put(slot);
    for (int i = 0; i < 8; i++) e.put(r32(src + 4 * i));
}
void b6ee0(Emit& e, uint32_t method, uint32_t first, uint32_t count)
{
    if (!count) return;
    const uint32_t full = count >> 8, part = count & 0xFF, n = full + (part ? 1 : 0);
    e.put((n << 18) | 0x40000000u | method);
    uint32_t p = first | 0xFF000000u;
    for (uint32_t i = 0; i < full; i++) { e.put(p); p += 0x100; }
    if (part) e.put((((part - 1) & 0xFF) << 24) | (p & 0xFFFFFF));
}
void b6f60(Emit& e, uint32_t unit, uint32_t tex)
{
    e.put((unit * 0x20 + 0x1A00) | 0x1C0000);
    for (int i = 0; i < 7; i++) e.put(r32(tex + 4 * i));
    e.put((unit * 4 + 0x1840) | 0x40000); e.put(r32(tex + 28));
}
void b6d20(Emit& e, uint32_t p)
{
    uint32_t a = (uint32_t)r16(p + 4) << 4, b = r16(p + 6);
    e.put(0x408E4); e.put(r32(p + 0xC)); e.put(0x41D60); e.put(r32(p + 8)); e.put(0x280B40);
    for (int i = 0; i < 10; i++) { e.put((b & 1) | (a & 0x10)); a >>= 1; b >>= 1; }
}
void f93c2c(Emit& e, TieCtx& c, uint32_t attrs, uint32_t n, uint32_t mask)
{
    uint32_t used = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t a = attrs + 4 * i, idx = r8(a);
        if ((1ull << (idx & 0x3F)) & mask) {
            used |= (uint32_t)((1ull << (idx & 0x3F)) & 0xFFFF);
            e.put((idx * 4 + 0x1740) | 0x40000); e.put(((uint32_t)r8(a + 3) << 8) | ((uint32_t)r8(a + 2) << 4) | r8(a + 1));
        }
    }
    uint32_t stale = c.mask & ~used & 0xFFFF; c.mask = used & 0xFFFF;
    for (uint32_t m = 0x1740; stale; stale >>= 1, m += 4) if (stale & 1) { e.put(m | 0x40000); e.put(2); }
    e.put(0x400C1714); e.put(0); e.put(0); e.put(0);
}
void f924a0(Emit& e, uint32_t vp)
{
    const uint32_t h0 = r16(vp), q = h0 >> 3, r = h0 - q * 8;
    uint32_t src = vp + r16(vp + 18);
    e.put(0x81E9C); e.put(0); e.put(0);
    for (uint32_t k = 0; k < q; k++) { e.put(0x800B80); for (int i = 0; i < 32; i++) e.put(r32(src + 4 * i)); src += 128; }
    if (r) { e.put((r * 0x100000) | 0xB80); for (uint32_t i = 0; i < 4 * r; i++) e.put(r32(src + 4 * i)); }
    e.put(0x81FF0); e.put(r32(vp + 4)); e.put(r32(vp + 8)); e.put(0x41EF8); e.put(r32(vp + 12));
    const uint32_t nc = r16(vp + 22), cs = vp + ((nc * 4 + 0x27) & 0xFFFFFFF0u);
    for (uint32_t k = 0; k < nc; k++) {
        e.put(0x141EFC); e.put(r32(vp + 24 + 4 * k));
        for (int i = 0; i < 4; i++) e.put(r32(cs + 16 * k + 4 * i));
    }
}
uint32_t base(void) { return r32(TOC_PTR); }
uint32_t gcm_ctx(void) { return r32(r32(base() - 0x7F48)); }

void tie_main(Emit& e, uint32_t records, uint32_t count, TieCtx& c, uint64_t* draws)
{
    const uint32_t b = base();
    const uint32_t vp = r32(r32(b - 0x7F38) + 0x9C), fp = r32(r32(b - 0x8000) + 0x170);
    const uint32_t attrs = r32(b - 0x7F34), mats = r32(r32(r32(b - 0x7F90)) + 4);
    if (c.vp != vp) { c.vp = vp; f924a0(e, vp); }
    if (c.fp == fp) { e.put(0x408E4); e.put(r32(fp + 0xC)); }   /* 0xB6D90 */
    else { b6d20(e, fp); c.fp = fp; }
    static const uint32_t pre[] = { 0x40A70, 0, 0x40310, 1, 0x80314, 0x302, 0x10303, 0x40A68, 1, 0x41680, 0x80000000u,
                                    0x41684, 0x80000008u };
    for (uint32_t v : pre) e.put(v);
    f93c2c(e, c, r32(attrs + 0x44), r32(attrs + 0x40), 3);
    uint32_t last_ff = 0, last_mat = 0xFFFFFFFFu;
    for (uint32_t k = 0; k < count && !e.over; k++) {
        const uint32_t rec = records + 16 * k, part = r32(rec + 4), inst = r32(rec + 8);
        const uint32_t mat = r16(part);
        e.put(0x80A78); e.any(); e.any();                         /* 0x7E240 POLYGON_OFFSET: values not checked */
        const uint32_t ff = r16(inst + 0xDE);
        if (ff != last_ff) { e.put(0x41834); e.put(0x901 - ff); last_ff = ff; }
        b6b80(e, 0x20, 0xB, inst);
        if (mat != last_mat) {
            last_mat = mat;
            const uint32_t tex = r32(mats + mat * 0x80 + 0x20);
            if (c.tex != tex) { b6f60(e, 0, tex); c.tex = tex; }
        }
        b6a00(e, 0x11, inst + 0xF0);
        const uint32_t ib = r32(inst + 0xD0);
        if (c.ib != ib) { e.put(0x8181C); e.put(ib & 0x1FFFFFFF); e.put((ib & 0x80000000u) ? 0x11 : 0x10); c.ib = ib; }
        const uint32_t sel = r16(part + 18), live = sel & r16(inst + 0xE4);
        e.put(0x41738); e.put((r32(inst + 0xC8) + (uint32_t)r16(part + 12) * 0x14) & 0x7FFFFFFF); e.put(0x41808); e.put(5);
        uint32_t first = r32(part + 4);
        if (sel == live) b6ee0(e, 0x1824, first, r16(part + 8));
        else {
            const uint32_t n = r16(inst + 0xE6), lst = r32(part + 24);
            uint32_t bit = 1;
            for (uint32_t i = 0; i < n; i++, bit <<= 1) {
                const uint32_t cnt = r16(lst + 2 * i);
                if (live & bit) b6ee0(e, 0x1824, first, cnt);
                first += cnt;
            }
        }
        e.put(0x41808); e.put(0);
        (*draws)++;
    }
    static const uint32_t post[] = { 0x40A70, 1, 0x40310, 0, 0x40A68, 0, 0x41834, 0x901, 0x41738, 0 };
    for (uint32_t v : post) e.put(v);
}

/* SEH wrappers: a bad guest pointer rejects the span instead of crashing (no C++ objects in these frames) */
int seh_parse(uint32_t ea, uint32_t n, Parse* out)
{
    __try { return parse((const uint32_t*)(vm_base + ea), n, out); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int seh_tie(Emit* e, uint32_t records, uint32_t count, TieCtx* c, uint64_t* draws)
{
    __try { tie_main(*e, records, count, *c, draws); return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int seh_snap(Span* s)
{
    __try {
        const uint32_t c = gcm_ctx();
        s->c_ib = r32(c + 0x18); s->c_mask = r16(c + 0x1C); s->c_tex = r32(c + 0x20); s->c_fp = r32(c + 0x60);
        s->c_vp = r32(c + 100);
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
int seh_cmp(const Emit* e, uint32_t ea, uint32_t* word, uint32_t* exp, uint32_t* act, uint64_t* wild)
{
    __try {
        const uint32_t* p = (const uint32_t*)(vm_base + ea);
        for (uint32_t i = 0; i < e->n; i++) {
            const uint32_t a = _byteswap_ulong(p[i]);
            if (e->wild[i]) { (*wild)++; continue; }
            if (a != e->w[i]) { *word = i; *exp = e->w[i]; *act = a; return 0; }
        }
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

uint32_t* s_ew = nullptr; uint8_t* s_ewild = nullptr;

void reject(unsigned reason, const Span& s, uint32_t word, uint32_t exp, uint32_t act, uint32_t le, uint32_t la)
{
    sh_rej++; sh_reason[reason]++;
    if (s_nrej < 8) s_rej[s_nrej++] = Rej{ s_frame, s.records, s.count, word, exp, act, le, la, reason };
}

/* returns census flags 0x10 / 0x30 */
unsigned shadow_tie(const Span& s, uint32_t fifo1, uint32_t nwords)
{
    if (!s_ew) {
        s_ew = (uint32_t*)malloc(MAX_SPAN_WORDS * 4); s_ewild = (uint8_t*)malloc(MAX_SPAN_WORDS);
        if (!s_ew || !s_ewild) return 0;
    }
    sh_checked++;
    if (!s.snap) { reject(3, s, 0, 0, 0, 0, 0); return 0x10; }
    if (fifo1 < s.fifo0) { reject(5, s, 0, 0, 0, 0, 0); return 0x10; }
    Emit e{ s_ew, s_ewild, 0, MAX_SPAN_WORDS, 0 };
    TieCtx c{ s.c_vp, s.c_fp, s.c_ib, s.c_mask, s.c_tex };
    uint64_t draws = 0;
    const int r = seh_tie(&e, s.records, s.count, &c, &draws);
    if (r < 0) { reject(3, s, 0, 0, 0, 0, 0); return 0x10; }
    if (e.over) { reject(4, s, 0, 0, 0, e.n, nwords); return 0x10; }
    uint32_t word = 0, exp = 0, act = 0;
    uint64_t wild = 0;
    const uint32_t n = e.n < nwords ? e.n : nwords;
    Emit cut = e; cut.n = n;
    const int m = seh_cmp(&cut, s.fifo0, &word, &exp, &act, &wild);
    if (m < 0) { reject(3, s, 0, 0, 0, e.n, nwords); return 0x10; }
    if (!m) { reject(0, s, word, exp, act, e.n, nwords); return 0x10; }
    if (e.n != nwords) { reject(1, s, n, 0, 0, e.n, nwords); return 0x10; }
    sh_ok++; sh_wild += wild; sh_draws += draws;
    return 0x30;
}

void add_row(uint32_t bucket, uint32_t cb, uint32_t count, LONG64 dt, uint32_t bytes, const Parse& p, int ok)
{
    unsigned i = 0;
    for (; i < s_nrows; i++) if (s_rows[i].bucket == bucket && s_rows[i].callback == cb) break;
    if (i == s_nrows) {
        if (s_nrows == NROW) { s_lostrows++; return; }
        memset(&s_rows[i], 0, sizeof(Row)); s_rows[i].bucket = bucket; s_rows[i].callback = cb; s_nrows++;
    }
    Row& r = s_rows[i];
    r.calls++; r.records += count; r.ticks += (uint64_t)dt; r.bytes += bytes;
    r.begins += p.begins; r.indices += p.indices; r.arrays += p.arrays; r.flow += p.flow; r.bad += !ok; r.subcalls += p.calls;
}
}  // namespace

extern "C" uint32_t r1_native_span_begin(uint32_t bucket, uint32_t callback, uint32_t records, uint32_t count,
                                         uint32_t gcm_current)
{
    init_env();
    if (!s_census || !s_window || t_depth >= 4) return 0;
    Span& s = t_stack[t_depth++];
    s = Span{ bucket, callback, records, count, gcm_current, 0, 0, 0, 0, 0, 0, 0 };
    if (s_shadow && callback == TIE_MAIN) s.snap = seh_snap(&s);
    s.t0 = qpc();
    return t_depth;
}

extern "C" void r1_native_span_end(uint32_t token, uint32_t gcm_current)
{
    if (!token || token != t_depth) { if (token) t_depth = 0; return; }
    const LONG64 t1 = qpc();
    const Span s = t_stack[--t_depth];
    AcquireSRWLockExclusive(&s_lock);
    if (!s_window) { ReleaseSRWLockExclusive(&s_lock); return; }
    unsigned flags = 0;
    Parse p; memset(&p, 0, sizeof p);
    const uint32_t nwords = gcm_current >= s.fifo0 ? (gcm_current - s.fifo0) / 4 : 0;
    if (gcm_current < s.fifo0 || nwords > MAX_SPAN_WORDS) flags |= 4;
    else {
        const int r = seh_parse(s.fifo0, nwords, &p);
        flags |= r > 0 ? 1 : r < 0 ? 8 : 0;
        if (p.flow) flags |= 2;
    }
    if (s_shadow && s.callback == TIE_MAIN) {
        if (flags & 2) { sh_checked++; reject(2, s, 0, 0, 0, 0, nwords); flags |= 0x10; }
        else if (flags & 4) { sh_checked++; reject(5, s, 0, 0, 0, 0, nwords); flags |= 0x10; }
        else flags |= shadow_tie(s, gcm_current, nwords);
    }
    add_row(s.bucket, s.callback, s.count, t1 - s.t0, nwords * 4, p, (flags & 1) != 0);
    if (s_nrec < s_caprec) {
        const double ns = (double)(t1 - s.t0) * 1e9 / (double)s_freq;
        s_recs[s_nrec++] = r1_census_rec{ s_frame, s_seq, (uint8_t)s.bucket, (uint8_t)flags, s.callback, s.records,
                                          s.count, s.fifo0, gcm_current, (uint32_t)(ns > 4e9 ? 4e9 : ns),
                                          p.begins, p.indices, p.arrays };
    } else s_lostrec++;
    s_seq++;
    ReleaseSRWLockExclusive(&s_lock);
}

extern "C" void r1_native_frame_end(uint32_t)
{
    if (s_census <= 0 || !s_window) return;
    AcquireSRWLockExclusive(&s_lock);
    s_frame++; s_seq = 0;
    ReleaseSRWLockExclusive(&s_lock);
}

/* benchmark measurement start */
extern "C" void rfom_native_reset(void)
{
    init_env();
    if (!s_census) return;
    AcquireSRWLockExclusive(&s_lock);
    if (!s_freq) { LARGE_INTEGER v; QueryPerformanceFrequency(&v); s_freq = v.QuadPart; }
    if (!s_recs) {
        s_caprec = 4u << 20;   /* 4M spans x 40 B */
        s_recs = (r1_census_rec*)malloc(s_caprec * sizeof(r1_census_rec));
        if (!s_recs) s_caprec = 0;
    }
    s_nrows = s_lostrows = 0; s_nrec = s_lostrec = 0; s_frame = 0; s_seq = 0;
    sh_checked = sh_ok = sh_rej = sh_wild = sh_draws = 0; memset(sh_reason, 0, sizeof sh_reason); s_nrej = 0;
    s_window = true;
    ReleaseSRWLockExclusive(&s_lock);
}

/* benchmark report: table into the summary, spans into <dir>\drawcensus.bin; stops the window */
extern "C" void rfom_native_dump(FILE* f, unsigned frames, const char* dir)
{
    if (s_census <= 0 || !s_window) return;
    AcquireSRWLockExclusive(&s_lock);
    s_window = false;
    const double ms = 1000.0 / (double)s_freq, fr = frames ? (double)frames : 1.0;
    Row* rows = s_rows; const unsigned n = s_nrows;
    for (unsigned i = 1; i < n; i++)   /* by CPU time, descending */
        for (unsigned j = i; j > 0 && rows[j].ticks > rows[j - 1].ticks; j--) { Row t = rows[j]; rows[j] = rows[j - 1]; rows[j - 1] = t; }
    double tot_ms = 0, tot_kb = 0, tot_b = 0;
    for (unsigned i = 0; i < n; i++) { tot_ms += rows[i].ticks * ms; tot_kb += rows[i].bytes / 1024.0; tot_b += (double)rows[i].begins; }
    if (f) {
        fprintf(f, "draw census      RFOM_DRAWCENSUS (bucket dispatcher 0x6FEB0 spans; cpu = callback host time)\n");
        fprintf(f, "  total          %.3f ms/frame cpu, %.1f KB/frame FIFO, %.0f BEGIN/frame in %u (bucket, callback) rows\n",
                tot_ms / fr, tot_kb / fr, tot_b / fr, n);
        fprintf(f, "  bucket cb          calls/f  recs/f  cpu_ms/f  KB/f    begins/f  kidx/f   sub/f    flow  unparsed\n");
        for (unsigned i = 0; i < n && i < 48; i++) {
            const Row& r = rows[i];
            fprintf(f, "  0x%02X   0x%08X  %7.1f  %7.1f  %8.3f  %6.1f  %8.1f  %7.1f  %7.1f  %5llu  %llu\n", r.bucket, r.callback,
                    r.calls / fr, r.records / fr, r.ticks * ms / fr, r.bytes / 1024.0 / fr, r.begins / fr,
                    (r.indices + r.arrays) / 1000.0 / fr, r.subcalls / fr, (unsigned long long)r.flow, (unsigned long long)r.bad);
        }
        if (s_lostrows || s_lostrec) fprintf(f, "  (lost: %u rows, %zu span records)\n", s_lostrows, s_lostrec);
        if (s_shadow) {
            fprintf(f, "native shadow    RFOM_NATIVE_SHADOW tie main 0xA9F00: %llu spans checked, %llu accepted word-exact"
                       " (%llu draws, %llu poly-offset words not checked), %llu rejected"
                       " [diff %llu, length %llu, flow %llu, fault %llu, overflow %llu, wrap %llu]\n",
                    (unsigned long long)sh_checked, (unsigned long long)sh_ok, (unsigned long long)sh_draws,
                    (unsigned long long)sh_wild, (unsigned long long)sh_rej, (unsigned long long)sh_reason[0],
                    (unsigned long long)sh_reason[1], (unsigned long long)sh_reason[2], (unsigned long long)sh_reason[3],
                    (unsigned long long)sh_reason[4], (unsigned long long)sh_reason[5]);
            for (unsigned i = 0; i < s_nrej; i++) {
                const Rej& r = s_rej[i];
                fprintf(f, "  reject frame %u recs 0x%08X n %u reason %u: word %u exp 0x%08X act 0x%08X (len %u vs %u)\n",
                        r.frame, r.records, r.count, r.reason, r.word, r.exp, r.act, r.len_e, r.len_a);
            }
        }
    }
    if (dir && *dir && s_nrec) {
        char p[MAX_PATH + 32]; snprintf(p, sizeof p, "%s\\drawcensus.bin", dir);
        if (FILE* o = fopen(p, "wb")) {
            const uint32_t hdr[4] = { 0x53435231u /* "1RCS" */, 1u, (uint32_t)sizeof(r1_census_rec), (uint32_t)s_freq };
            fwrite(hdr, sizeof hdr, 1, o);
            fwrite(s_recs, sizeof(r1_census_rec), s_nrec, o);
            fclose(o);
        }
    }
    ReleaseSRWLockExclusive(&s_lock);
}
