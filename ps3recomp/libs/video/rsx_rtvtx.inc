/* Draws whose vertex or index data is memory the GPU last wrote.
 *
 * On the RSX a render target lives in guest memory: a later draw can fetch its
 * vertices or indices from a surface an earlier pass rendered, and an NV3089
 * copy out of a rendered surface moves real pixels. Here surfaces only exist on
 * the host GPU (nothing is written back), so such a draw reads whatever the
 * CPU left there -- RPCS3 shows the same "geometry explosions" with Write Color
 * Buffers off (#15671). Fall of Man's out-of-bounds water shows stray
 * triangles; this names the draws that do it.
 *
 * Every colour/depth target a draw renders into (and every NV3089 destination
 * whose source is such a target) is recorded with a sample hash of its guest
 * bytes. A draw whose attribute or index range overlaps one whose guest bytes
 * are UNCHANGED since the GPU wrote it reads data the RSX would have
 * overwritten: stale. A changed hash means the CPU/SPU rewrote the memory, and
 * the record is dropped.
 *
 *   RFOM_RTVTX_DBG=1   "[RTVTX]" lines: each such draw once (program, attribute,
 *                      range, surface), and a 5 s count. Off by default.
 *   RFOM_RTVTX_SKIP=1  drop those draws instead of drawing stale data (stray
 *                      triangles become missing geometry). Off by default.
 *   RSX_RTVTX_FAST=1   the same checks with the same results, cheaper on the
 *                      FIFO thread: a draw whose ranges cannot touch any live
 *                      surface skips the index walk and the per-range scans,
 *                      and an unchanged set of targets is not re-marked.
 *                      Off by default.
 */

static int rtvtx_dbg(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RFOM_RTVTX_DBG"); v = e ? atoi(e) : 0; }
    return v;
}
static int rtvtx_skip(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RFOM_RTVTX_SKIP"); v = e ? atoi(e) : 0; }
    return v;
}
static int rtvtx_on(void) { return rtvtx_dbg() || rtvtx_skip(); }
static int rtvtx_fast(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("RSX_RTVTX_FAST"); v = (e && atoi(e) > 0) ? 1 : 0; }
    return v;
}

enum { RTVTX_COLOUR = 0, RTVTX_ZETA = 1, RTVTX_BLIT = 2 };
typedef struct {
    u32 lo, hi;          /* local-memory byte range [lo, hi) */
    u32 surf, pitch, fmt;
    u64 frame;           /* s_gsamp_clock at the last GPU write */
    u64 hash;
    u8  kind, live, pending;   /* pending: hash after the (blit) copy lands */
} RtvtxRange;
#define RTVTX_N 64
static RtvtxRange s_rtvtx[RTVTX_N];
static u32 s_rtvtx_reads, s_rtvtx_stale, s_rtvtx_skipped;
/* RSX_RTVTX_FAST: s_rtvtx_gen moves on every change to s_rtvtx; the bounds of
 * the live ranges are rebuilt from it; s_rtvtx_npend counts pending marks. */
static u32 s_rtvtx_gen = 1, s_rtvtx_bgen, s_rtvtx_npend;
static u32 s_rtvtx_blo, s_rtvtx_bhi;   /* union of the live ranges, [blo, bhi); empty when blo >= bhi */
static void rtvtx_bounds(void)
{
    if (s_rtvtx_bgen == s_rtvtx_gen) return;
    u32 lo = 0xFFFFFFFFu, hi = 0;
    for (int i = 0; i < RTVTX_N; i++)
        if (s_rtvtx[i].live) { if (s_rtvtx[i].lo < lo) lo = s_rtvtx[i].lo; if (s_rtvtx[i].hi > hi) hi = s_rtvtx[i].hi; }
    s_rtvtx_blo = lo; s_rtvtx_bhi = hi; s_rtvtx_bgen = s_rtvtx_gen;
}
static int rtvtx_may_overlap(u64 lo, u64 hi)
{
    rtvtx_bounds();
    return s_rtvtx_blo < s_rtvtx_bhi && hi > s_rtvtx_blo && lo < s_rtvtx_bhi;
}

static u64 rtvtx_hash(u32 lo, u32 hi)
{
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    if (!vm_base || hi <= lo || hi > 0x10000000u) return 0;
    const u32 base = cellGcmResolveLocated(1, 0);
    if (base == 0xFFFFFFFFu) return 0;
    const u8* p = vm_base + base;
    const u32 len = hi - lo, chunk = 32, n = 64;
    u64 h = 1469598103934665603ull ^ len;
    for (u32 i = 0; i < n; i++) {
        u32 o = lo + (u32)(((u64)len * i) / n);
        u32 c = (o + chunk <= hi) ? chunk : hi - o;
        for (u32 k = 0; k < c; k++) { h ^= p[o + k]; h *= 1099511628211ull; }
    }
    return h;
}

static void rtvtx_mark(u32 lo, u32 hi, u32 surf, u32 pitch, u32 fmt, u8 kind, int pending)
{
    if (hi <= lo || hi > 0x10000000u) return;
    const u64 now = s_gsamp_clock;
    int slot = -1, freei = -1, old = -1;
    for (int i = 0; i < RTVTX_N; i++) {
        const RtvtxRange* r = &s_rtvtx[i];
        if (r->live && r->kind == kind && r->surf == surf) { slot = i; break; }
        if (!r->live) { if (freei < 0) freei = i; }
        else if (old < 0 || r->frame < s_rtvtx[old].frame) old = i;
    }
    if (slot < 0) slot = freei >= 0 ? freei : old;
    RtvtxRange* r = &s_rtvtx[slot];
    /* one hash per surface per frame: the guest bytes do not move between GPU
     * writes, so a later draw into the same surface finds the same hash */
    if (r->live && r->kind == kind && r->surf == surf && r->lo == lo && r->hi == hi &&
        r->frame == now && !pending) return;
    r->lo = lo; r->hi = hi; r->surf = surf; r->pitch = pitch; r->fmt = fmt;
    r->kind = kind; r->frame = now; r->live = 1; r->pending = (u8)(pending != 0);
    r->hash = pending ? 0 : rtvtx_hash(lo, hi);
    s_rtvtx_gen++;
    if (pending) s_rtvtx_npend++;
}

static void rtvtx_settle(void)
{
    if (rtvtx_fast() && !s_rtvtx_npend) return;   /* nothing marked pending since the last settle */
    s_rtvtx_npend = 0;
    for (int i = 0; i < RTVTX_N; i++)
        if (s_rtvtx[i].live && s_rtvtx[i].pending) {
            s_rtvtx[i].hash = rtvtx_hash(s_rtvtx[i].lo, s_rtvtx[i].hi);
            s_rtvtx[i].pending = 0;
            s_rtvtx_gen++;
        }
}

/* The draw about to be recorded renders into these targets. */
static void rtvtx_note_targets_impl(const rsx_state* st);
static void rtvtx_note_targets(const rsx_state* st)
{
    if (!st) return;
    if (!rtvtx_fast()) { rtvtx_note_targets_impl(st); return; }
    /* Every input rtvtx_mark reads. When the last call changed nothing (each
     * mark found its surface already recorded this frame) and nothing changed
     * since, this call would change nothing either. */
    static u32 key[16], key_gen; static u64 key_clock; static int key_ok;
    u32 k[16];
    k[0] = st->surface_clip_y + st->surface_clip_h; k[1] = st->color_target;
    k[2] = (st->color_mask & 0x01010101u) ? 1u : 0u; k[3] = st->surface_format;
    for (int t = 0; t < 4; t++) { k[4 + t] = st->surface_color_offset[t]; k[8 + t] = st->surface_color_pitch[t]; }
    k[12] = (u32)st->depth_test_enable; k[13] = (u32)st->depth_mask;
    k[14] = st->surface_zeta_pitch; k[15] = st->surface_zeta_offset;
    const u64 clock = s_gsamp_clock;
    if (key_ok && key_gen == s_rtvtx_gen && key_clock == clock && !memcmp(k, key, sizeof k)) return;
    const u32 g0 = s_rtvtx_gen;
    rtvtx_note_targets_impl(st);
    key_ok = s_rtvtx_gen == g0 && s_gsamp_clock == clock;
    memcpy(key, k, sizeof k); key_gen = s_rtvtx_gen; key_clock = clock;
}
static void rtvtx_note_targets_impl(const rsx_state* st)
{
    const u32 rows = st->surface_clip_y + st->surface_clip_h;
    if (!rows || rows > 4096) return;
    u32 mask = 0;
    switch (st->color_target) {
    case 1: mask = 1; break;  case 2: mask = 2; break;
    case 0x13: mask = 3; break; case 0x17: mask = 7; break; case 0x1F: mask = 15; break;
    }
    if (st->color_mask & 0x01010101u)
        for (int t = 0; t < 4; t++) {
            const u32 off = st->surface_color_offset[t] & 0x0FFFFFFFu, pitch = st->surface_color_pitch[t];
            if (!(mask & (1u << t)) || pitch < 16 || pitch > 0x10000u) continue;
            rtvtx_mark(off, off + pitch * rows, off, pitch, st->surface_format & 0x1Fu, RTVTX_COLOUR, 0);
        }
    if (st->depth_test_enable && st->depth_mask && st->surface_zeta_pitch >= 16 &&
        st->surface_zeta_pitch <= 0x10000u) {
        const u32 off = st->surface_zeta_offset & 0x0FFFFFFFu;
        rtvtx_mark(off, off + st->surface_zeta_pitch * rows, off, st->surface_zeta_pitch,
                   (st->surface_format >> 5) & 7u, RTVTX_ZETA, 0);
    }
}

/* Overlap of [lo, hi) with a surface whose guest bytes are still what they
 * were when the GPU wrote it. Returns the entry or NULL. */
static RtvtxRange* rtvtx_find_stale(u32 lo, u32 hi)
{
    if (rtvtx_fast() && !rtvtx_may_overlap(lo, hi)) return NULL;
    for (int i = 0; i < RTVTX_N; i++) {
        RtvtxRange* r = &s_rtvtx[i];
        if (!r->live || hi <= r->lo || lo >= r->hi) continue;
        if (rtvtx_hash(r->lo, r->hi) != r->hash) { r->live = 0; s_rtvtx_gen++; continue; }   /* CPU/SPU rewrote it */
        return r;
    }
    return NULL;
}

static void rtvtx_report(const rsx_state* st, const char* what, int attr, u32 lo, u32 hi,
                         u32 prim, u32 first, u32 count, const RtvtxRange* r)
{
    static u32 seen[256]; static int ns = 0;
    const u32 key = (r->surf * 2654435761u) ^ (lo * 40503u) ^ ((u32)attr << 28) ^ st->shader_program;
    for (int i = 0; i < ns; i++) if (seen[i] == key) return;
    if (ns >= 256) return;
    seen[ns++] = key;
    static const char* kinds[3] = { "colour target", "depth target", "NV3089 copy of a rendered surface" };
    u32 vph = 2166136261u;
    { const u32 s = st->transform_program_start * 16u;
      for (u32 k = s; k < s + 64u && k < sizeof st->vp_ucode; k++) { vph ^= st->vp_ucode[k]; vph *= 16777619u; } }
    fprintf(stderr, "[RTVTX] fp=0x%08X vp_start=%u vp_hash=%08X prim=%u first=%u count=%u: %s",
            st->shader_program, st->transform_program_start, vph, prim, first, count, what);
    if (attr >= 0) {
        const rsx_vertex_attrib* a = &st->vertex_attribs[attr];
        fprintf(stderr, " a%d (type %u size %u stride %u)", attr, a->type, a->size, a->stride);
    }
    fprintf(stderr, " reads 0x%07X-0x%07X inside %s 0x%07X (pitch %u fmt 0x%X, %u..0x%07X),"
            " drawn %llu frame(s) ago, guest bytes never rewritten -> stale%s%c",
            lo, hi, kinds[r->kind < 3 ? r->kind : 0], r->surf, r->pitch, r->fmt, r->lo, r->hi,
            (unsigned long long)(s_gsamp_clock - r->frame), rtvtx_skip() ? " (draw skipped)" : "", 10);
}

static u32 rtvtx_attr_bytes(const rsx_vertex_attrib* a)
{
    static const u8 elem[8] = { 0, 2, 4, 2, 1, 2, 4, 1 };
    const u32 n = a->size ? a->size : 4;
    if (a->type == 6) return 4;   /* CMP: one packed word */
    return n * (a->type < 8 ? elem[a->type] : 4u);
}

/* Called as a draw is issued. Returns 1 to drop the draw (RFOM_RTVTX_SKIP). */
static int rtvtx_draw(u32 prim, u32 first, u32 count, int indexed)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    if (!rtvtx_on() || !st || !count) return 0;
    rtvtx_settle();
    const int fast = rtvtx_fast();
    int any = 0;
    if (fast) { rtvtx_bounds(); any = s_rtvtx_blo < s_rtvtx_bhi; }
    else for (int i = 0; i < RTVTX_N && !any; i++) any = s_rtvtx[i].live;
    int stale = 0;
    if (any) {
        u32 vmin = first, vmax = first + count - 1;
        const int ilocal = (st->index_array_dma & 0xFu) == 0;
        const u32 isz = (((st->index_array_dma >> 4) & 0xFu) == 1) ? 2u : 4u;
        int walk = indexed;
        if (walk && fast) {
            /* Any index the walk can find lies in [0, imax]: when no enabled
             * attribute's range over all of those can touch a live surface,
             * the attribute checks below find nothing, whatever vmin/vmax are. */
            const u32 imax = isz == 2 ? 0xFFFEu : 0xFFFFFFFEu;
            int need = 0;
            if (st->vertex_data_base_index > 0xFFFFFFFFu - imax) need = 1;   /* vmax + base index could wrap */
            for (int ai = 0; ai < 16 && !need; ai++) {
                const rsx_vertex_attrib* a = &st->vertex_attribs[ai];
                if (!a->enabled || !a->stride || (a->offset & 0x80000000u) || a->frequency > 1) continue;
                const u32 base = ((a->offset & 0x7FFFFFFFu) + st->vertex_data_base_offset) & 0x0FFFFFFFu;
                const u64 lo64 = base + (u64)st->vertex_data_base_index * a->stride;
                u64 hi64 = base + (u64)(imax + st->vertex_data_base_index) * a->stride + rtvtx_attr_bytes(a);
                if (hi64 > 0x10000000ull) hi64 = 0x10000000ull;   /* a checked range never ends above this */
                if (lo64 < hi64 && rtvtx_may_overlap(lo64, hi64)) need = 1;
            }
            if (!need) { walk = 0; vmin = 1; vmax = 0; }
        }
        if (indexed && walk) {
            extern uint8_t* vm_base;
            extern u32 cellGcmResolveLocated(int local, u32 offset);
            const u32 ib = cellGcmResolveLocated(ilocal, st->index_array_offset);
            vmin = 0xFFFFFFFFu; vmax = 0;
            if (vm_base && ib != 0xFFFFFFFFu)
                for (u32 k = 0; k < count; k++) {
                    const u8* p = vm_base + ib + (u64)(first + k) * isz;
                    const u32 v = isz == 2 ? ((u32)p[0] << 8 | p[1])
                                           : ((u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]);
                    if (isz == 2 ? v == 0xFFFFu : v == 0xFFFFFFFFu) continue;   /* restart */
                    if (v < vmin) vmin = v;
                    if (v > vmax) vmax = v;
                }
        }
        if (indexed) {
            if (ilocal) {
                const u32 lo = (st->index_array_offset & 0x0FFFFFFFu) + first * isz, hi = lo + count * isz;
                const RtvtxRange* r = rtvtx_find_stale(lo, hi);
                if (r) { stale = 1; if (rtvtx_dbg()) rtvtx_report(st, "index buffer", -1, lo, hi, prim, first, count, r); }
            }
        }
        if (vmin <= vmax)
            for (int ai = 0; ai < 16; ai++) {
                const rsx_vertex_attrib* a = &st->vertex_attribs[ai];
                if (!a->enabled || !a->stride || (a->offset & 0x80000000u) || a->frequency > 1) continue;
                const u32 base = ((a->offset & 0x7FFFFFFFu) + st->vertex_data_base_offset) & 0x0FFFFFFFu;
                const u64 lo64 = base + (u64)(vmin + st->vertex_data_base_index) * a->stride;
                const u64 hi64 = base + (u64)(vmax + st->vertex_data_base_index) * a->stride + rtvtx_attr_bytes(a);
                if (hi64 > 0x10000000ull) continue;
                const RtvtxRange* r = rtvtx_find_stale((u32)lo64, (u32)hi64);
                if (r) { stale = 1; if (rtvtx_dbg()) rtvtx_report(st, "vertex attribute", ai, (u32)lo64, (u32)hi64, prim, first, count, r); }
            }
    }
    rtvtx_note_targets(st);
    if (stale) { s_rtvtx_stale++; if (rtvtx_skip()) s_rtvtx_skipped++; }
    if (rtvtx_dbg()) {
        static DWORD t0 = 0; const DWORD t = GetTickCount();
        s_rtvtx_reads++;
        if (!t0) t0 = t;
        if (t - t0 >= 5000) {
            fprintf(stderr, "[RTVTX] 5 s: %u draws, %u read stale GPU-written memory, %u skipped%c",
                    s_rtvtx_reads, s_rtvtx_stale, s_rtvtx_skipped, 10);
            t0 = t; s_rtvtx_reads = s_rtvtx_stale = s_rtvtx_skipped = 0;
        }
    }
    return stale && rtvtx_skip();
}

/* NV3089 copy (cellGcmSys.c), before its guest-memory copy runs: a source
 * inside a stale rendered surface makes the destination stale too. */
void rsx_d3d12_rtvtx_blit(u32 src_off, u32 src_bytes, u32 dst_off, u32 dst_bytes)
{
    if (!rtvtx_on() || !src_bytes || !dst_bytes) return;
    rtvtx_settle();
    src_off &= 0x0FFFFFFFu; dst_off &= 0x0FFFFFFFu;
    if (!rtvtx_find_stale(src_off, src_off + src_bytes)) return;
    rtvtx_mark(dst_off, dst_off + dst_bytes, dst_off, 0, 0, RTVTX_BLIT, 1);
}
