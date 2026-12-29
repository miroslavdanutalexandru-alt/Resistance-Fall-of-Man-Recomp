#include "cellGcmSys.c"
#include "rsx_dispatch.h"
#include "rsx_capture.h"
#include "rsx_shader_spirv.h"
#include "depth_shader.inc"
#include <math.h>

static u32 hits;
static inline u32 read_be(const u8* p)
{
    u32 v;
    memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}

static inline void record_header(u32 off, u32 w)
{
    s_last_ring_off = off + 4;
    s_tr_off[s_tr_i % GCM_TRACE_N] = off;
    s_tr_w[s_tr_i % GCM_TRACE_N] = w;
    ++s_tr_i;
}
#include "specialized.inc"

extern const rsx_dispatch* probe_reset(int watched);
extern int probe_constants(void);
static int resume, watched;
static u32 subchannel_limit = 1;
enum { base_ea = 0x1000000, start_io = 0x4000, groups = 4096 };
static const u32 sequence[] = {0x8181c, 0x100, 0x10, 0x41808, 5, 0x40041824, 0x02000007, 0x41808, 0};
static const int headers[] = {0, 3, 5, 7};
static struct result {
    u32 events[5][7], total, get, last, count, trace, flip, control_get;
    u32 offsets[GCM_TRACE_N], words[GCM_TRACE_N];
    rsx_dispatch dispatch;
} samples[2];
static struct result* current;
static u32 cases;

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "case %u line %d: %s\n", cases, __LINE__, #x); exit(1); } } while (0)

void probe_event(u32 kind, const rsx_dispatch* state, u32 first, u32 count)
{
    if (!current) return;
    CHECK(current->total < 5);
    const u32 event[] = {kind, first, count, state->regs[0x181c >> 2],
                         state->regs[0x1820 >> 2], state->current_primitive, s_fifo_getoff};
    memcpy(current->events[current->total++], event, sizeof event);
}

static void fill(u32 ea, u32 io, u32 seed, int mismatch)
{
    for (int j = 0; j < 9; j++) {
        u32 v = sequence[j];
        if (j == 1) v += seed * 4;
        if (j == 2) v ^= seed & 1;
        if (j == 4) v += seed & 1;
        if (j == 6) v += seed;
        if (j == mismatch) v ^= 0x40000000u;
        vm_write32(ea + io + 4 * j, v);
    }
}

static void compare(u32 io, u32 put, int budget, u32 flip, int expect)
{
    ++cases;
    for (int k = 0; k < 2; ++k) {
        current = &samples[k];
        memset(current, 0, sizeof *current);
        const rsx_dispatch* state = probe_reset(watched);
        s_fifo_getoff = io;
        s_pos_flip_io = flip;
        s_last_ring_off = 0;
        s_tr_i = 63;
        memset(s_tr_off, 0, sizeof s_tr_off);
        memset(s_tr_w, 0, sizeof s_tr_w);
        hits = 0;
        int (*walk)(u32, int, u32) = k ? specialized : gcm_fifo_packets;
        if (resume) {
            fill(base_ea, io - 12, 1, -1);
            s_fifo_getoff = io - 12;
            CHECK(walk(io, 5, subchannel_limit) == 1 && s_fifo_getoff == io);
            fill(base_ea, io, 37, -1);
        }
        u32 ea = gcm_io2ea(io);
        u8 before[36];
        if (ea) memcpy(before, vm_ptr8(ea), sizeof before);
        current->count = walk(put, budget, subchannel_limit);
        if (ea) CHECK(!memcmp(before, vm_ptr8(ea), sizeof before));
        current->get = s_fifo_getoff;
        current->last = s_last_ring_off;
        current->flip = s_pos_flip_io;
        current->control_get = vm_read32(GCM_CONTROL_GUEST_ADDR + 4);
        current->trace = s_tr_i;
        memcpy(current->offsets, s_tr_off, sizeof s_tr_off);
        memcpy(current->words, s_tr_w, sizeof s_tr_w);
        memcpy(&current->dispatch, state, sizeof *state);
        CHECK(hits == (k ? expect : 0));
    }
    CHECK(!memcmp(&samples[0], &samples[1], sizeof samples[0]));
    if (expect) {
        CHECK(current->total == 3 && current->count == 4 && current->get == io + 36);
        CHECK(current->events[1][0] == 2);
    }
}

static void timings(int mismatch)
{
    LARGE_INTEGER freq, a, b;
    QueryPerformanceFrequency(&freq);
    current = NULL;
    g_rsx_capture_on = 0;
    s_pos_flip_io = GCM_NO_POS_FLIP;
    for (u32 i = 0; i < groups; i++)
        fill(base_ea, start_io + 36 * i, i, mismatch);
    const int order[] = {0, 1, 0, 1, 1, 0, 0, 1};
    double sums[2] = {0};
    for (int j = 0; j < 8; j++) {
        const int k = order[j];
        const rsx_dispatch* state = probe_reset(0);
        hits = 0;
        const int repeats = 128;
        const u32 end = start_io + 36 * groups;
        QueryPerformanceCounter(&a);
        for (int r = 0; r < repeats; r++) {
            s_fifo_getoff = start_io;
            int n = k ? specialized(end, groups * 4, 1) : gcm_fifo_packets(end, groups * 4, 1);
            CHECK(n == groups * 4 && s_fifo_getoff == end);
        }
        QueryPerformanceCounter(&b);
        CHECK(state->regs[0x181c >> 2] == 0x100 + 4 * (groups - 1));
        CHECK(hits == (k && mismatch < 0 ? groups * repeats * 24 / 32 : 0));
        const double ns = (b.QuadPart - a.QuadPart) * 1e9 / freq.QuadPart / repeats / groups;
        if (j >= 2) {
            sums[k] += ns;
            printf("%s %s %.2f ns/group hits=%u\n", mismatch < 0 ? "match" : "miss",
                   k ? "guarded" : "packet", ns, hits);
        }
    }
    printf("mean %s packet=%.2f guarded=%.2f delta=%+.2f%%\n", mismatch < 0 ? "match" : "miss",
           sums[0] / 3, sums[1] / 3, 100 * (sums[1] / sums[0] - 1));
}

static void probe_depth(void)
{
    char log[1024] = {0};
    u32* words = NULL;
    u32 n = rsx_hlsl_to_spirv(kHelperPackPS, RSX_SPV_STAGE_FRAGMENT, &words, log, sizeof log);
    if (!n) fprintf(stderr, "%s\n", log);
    CHECK(n > 5 && words[0] == 0x07230203);
    u32 rounded = 0, converted = 0;
    for (u32 i = 5; i < n;) {
        const u32 len = words[i] >> 16, op = words[i] & 65535;
        CHECK(len && len <= n - i);
        // GLSL.std.450 RoundEven feeding OpConvertFToU.
        if (op == 12 && len == 6 && words[i + 4] == 2) rounded = words[i + 2];
        if (op == 109 && len == 4 && rounded && words[i + 3] == rounded) converted++;
        i += len;
    }
    CHECK(converted == 1);
    free(words);
    u32 old_errors = 0;
    for (u32 z = 0; z <= 0xffffff; ++z) {
        const float depth = (float)z / 16777215.0f;
        const float scaled = depth * 16777215.0f;
        const u32 old = (u32)(scaled + 0.5f) & 0xffffff;
        old_errors += old != z;
        CHECK((u32)nearbyintf(scaled) == z);
        if (z == 0xffffff) CHECK(old == 0);
    }
    printf("D24 roundtrip: prior mismatches=%u corrected=0/16777216\n", old_errors);
}

int main(void)
{
    CHECK(vm_init() == CELL_OK);
    CHECK(vm_commit(VM_HLE_INJECT_BASE, VM_HLE_INJECT_SIZE) == CELL_OK);
    CHECK(vm_commit(0xc0000000u, 0x100000) == CELL_OK);
    CHECK(cellGcm_syscall_bringup(0x100000) == 0xc0000000u);
    cellGcm_syscall_iomap(base_ea, 0, 0x100000);
    cellGcm_syscall_set_fifo(start_io, start_io);
    gcm_walk_next_init();
    const u32 end = start_io + 36, none = GCM_NO_POS_FLIP;
    for (u32 i = 0; i < 32; i++) {
        const u32 io = start_io + i * 4;
        fill(base_ea, io, i, -1);
        compare(io, io + 36, 4, none, i < 24);
    }
    for (int i = 0; i < 4; i++) {
        fill(base_ea, start_io, 1, headers[i]);
        compare(start_io, end, 4, none, 0);
    }
    fill(base_ea, start_io, 2, -1);
    compare(start_io, end, 4, end, 1);
    for (int i = 1; i < 4; i++) {
        const u32 boundary = start_io + headers[i] * 4;
        compare(start_io, boundary, 4, none, 0);
        CHECK(current->get == boundary);
        compare(start_io, end, 4, boundary, 0);
        CHECK(current->get == boundary);
        compare(start_io, end, i, none, 0);
    }
    g_rsx_capture_on = 1;
    compare(start_io, end, 4, none, 0);
    g_rsx_capture_on = 0;
    compare(start_io, start_io - 4, 4, none, 0);
    CHECK(current->get == end);
    compare(start_io, end, 4, start_io - 4, 0);
    subchannel_limit = 0;
    compare(start_io, end, 4, none, 0);
    subchannel_limit = 1;
    watched = 1;
    compare(start_io, end, 4, none, 0);
    watched = 0;
    resume = 1;
    compare(start_io, end, 4, none, 1);
    resume = 0;
    CHECK(current->events[1][1] == 44 && current->events[1][3] == 0x194);
    vm_write32(base_ea + start_io + 20, 0x4004006c);
    compare(start_io, end, 4, none, 0);
    CHECK(current->get == start_io + 20);
    fill(base_ea, 0xffff4, 0, -1);
    compare(0xffff4, 0x100018, 4, none, 0);
    CHECK(current->get == 0x100000);
    cellGcm_syscall_iounmap(0, 0x100000);
    compare(start_io, end, 4, none, 0);
    CHECK(!current->count);
    cellGcm_syscall_iomap(base_ea + 0x100000, 0, 0x100000);
    fill(base_ea + 0x100000, start_io, 77, -1);
    compare(start_io, end, 4, none, 1);
    CHECK(current->events[1][1] == 84);
    cellGcm_syscall_iounmap(0, 0x100000);
    cellGcm_syscall_iomap(base_ea, 0, 0x100000);
    printf("packet differential %u cases passed\n", cases);
    CHECK(probe_constants());
    puts("transform constant barrier: 8 cases passed");
    probe_depth();
    if (getenv("R1_PACKET_TIMINGS")) {
        timings(-1);
        timings(7);
    }
    vm_shutdown();
    return 0;
}
