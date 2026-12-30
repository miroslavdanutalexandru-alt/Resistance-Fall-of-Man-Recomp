/* V2 part A: RFOM_GPU_TIMING "[gputime]" (r1_gputime.h) against OLD gpt_harvest's rules; the engine
 * section on a mock Vulkan (off = no pool, no stamps); the hooks in the generated encoder.
 * argv: expect_on (RFOM_GPU_TIMING in the environment), the generated rsx_vulkan_encode.inc. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* --- a mock of the Vulkan names the engine section uses --- */
typedef uint32_t u32;
typedef struct MockPool* VkQueryPool;
typedef struct MockCmd* VkCommandBuffer;
typedef struct MockDev* VkDevice;
typedef struct MockPhys* VkPhysicalDevice;
typedef int VkResult;
typedef uint64_t VkDeviceSize;
typedef u32 VkQueryResultFlags;
typedef enum { VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT = 1, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT = 0x2000 } VkPipelineStageFlagBits;
#define VK_SUCCESS 0
#define VK_NOT_READY 1
#define VK_NULL_HANDLE 0
#define VK_QUERY_RESULT_64_BIT 1
#define VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO 11
#define VK_QUERY_TYPE_TIMESTAMP 2
typedef struct { int sType; const void* pNext; u32 flags; int queryType; u32 queryCount; u32 pipelineStatistics; } VkQueryPoolCreateInfo;
typedef struct { u32 queueFlags, queueCount, timestampValidBits; } VkQueueFamilyProperties;
typedef void (*PFN_vkVoidFunction)(void);
typedef void (*PFN_vkCmdWriteTimestamp)(VkCommandBuffer, VkPipelineStageFlagBits, VkQueryPool, u32);
typedef VkResult (*PFN_vkGetQueryPoolResults)(VkDevice, VkQueryPool, u32, u32, size_t, void*, VkDeviceSize, VkQueryResultFlags);
#define ENG_SLOTS_MAX 8

static VkDevice s_dev = (VkDevice)(uintptr_t)0x10;
static VkPhysicalDevice s_phys = (VkPhysicalDevice)(uintptr_t)0x20;
static u32 s_qfam = 1, s_slot;
static VkCommandBuffer s_cmd = (VkCommandBuffer)(uintptr_t)0x30;
static struct { struct { float timestampPeriod; } limits; } s_props = { { 1.0f } };

static int m_pools, m_destroyed, m_resets, m_stamps, m_reads, m_bits = 64, m_ready = VK_SUCCESS;
static u32 m_q[64]; static int m_stage[64]; static unsigned long long m_ts[ENG_SLOTS_MAX * 4];
static void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice p, u32* n, VkQueueFamilyProperties* q)
{
    (void)p;
    if (!q) { *n = 2; return; }
    for (u32 i = 0; i < *n; i++) { memset(&q[i], 0, sizeof q[i]); q[i].timestampValidBits = (u32)m_bits; }
}
static void mock_write_ts(VkCommandBuffer c, VkPipelineStageFlagBits st, VkQueryPool p, u32 q)
{
    (void)c; (void)p;
    if (m_stamps < 64) { m_q[m_stamps] = q; m_stage[m_stamps] = (int)st; }
    m_stamps++;
}
static VkResult mock_results(VkDevice d, VkQueryPool p, u32 first, u32 n, size_t sz, void* out, VkDeviceSize stride, VkQueryResultFlags fl)
{
    (void)d; (void)p; (void)stride;
    m_reads++;
    if (fl != VK_QUERY_RESULT_64_BIT || sz < n * 8u) return -1;   /* 64-bit, never WAIT */
    memcpy(out, &m_ts[first], n * 8u);
    return m_ready;
}
static PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char* n)
{
    (void)d;
    if (!strcmp(n, "vkCmdWriteTimestamp")) return (PFN_vkVoidFunction)mock_write_ts;
    if (!strcmp(n, "vkGetQueryPoolResults")) return (PFN_vkVoidFunction)mock_results;
    return NULL;
}
static VkResult vkCreateQueryPool(VkDevice d, const VkQueryPoolCreateInfo* ci, const void* a, VkQueryPool* p)
{
    (void)d; (void)a;
    if (ci->queryType != VK_QUERY_TYPE_TIMESTAMP || ci->queryCount < ENG_SLOTS_MAX * 4u) return -1;
    m_pools++; *p = (VkQueryPool)(uintptr_t)0x40;
    return VK_SUCCESS;
}
static void vkDestroyQueryPool(VkDevice d, VkQueryPool p, const void* a) { (void)d; (void)p; (void)a; m_destroyed++; }
static void vkCmdResetQueryPool(VkCommandBuffer c, VkQueryPool p, u32 first, u32 n) { (void)c; (void)p; if (first % 4 == 0 && n == 4) m_resets++; }

#define R1_GPUTIME_ENGINE
#include "r1_gputime.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b) { b[fread(b, 1, (size_t)n, f)] = 0; }
    fclose(f);
    return b;
}
static int count(const char* s, const char* what)
{
    int n = 0;
    for (const char* p = s; (p = strstr(p, what)) != NULL; p += strlen(what)) n++;
    return n;
}
static long at(const char* s, const char* what, long from)
{
    if (from < 0) return -1;
    const char* p = strstr(s + from, what);
    return p ? (long)(p - s) : -1;
}

/* One engine frame on slot `slot`: the order eng_submit runs the hooks in. */
static void frame(u32 slot, int fsr)
{
    s_slot = slot;
    r1_gpt_harvest();
    r1_gpt_begin();
    if (fsr) { r1_gpt_fsr_stamp(1); r1_gpt_fsr_stamp(2); r1_gpt_fsr_stamp(1); r1_gpt_fsr_stamp(2); }
    r1_gpt_end();
}

int main(int argc, char** argv)
{
    const int expect_on = argc > 1 ? atoi(argv[1]) : 0;
    r1_gpt_state s; char line[256];

    /* switches: OLD's atoi(RFOM_GPU_TIMING) > 0, RFOM_GPU_TIMING_SEC default 5 */
    r1_gpt_init(&s, NULL, NULL); CHECK(!s.on && s.sec == 5.0);
    r1_gpt_init(&s, "0", "2"); CHECK(!s.on && s.sec == 2.0);
    r1_gpt_init(&s, "1", "0"); CHECK(s.on && s.sec == 5.0);
    r1_gpt_init(&s, getenv("RFOM_GPU_TIMING"), NULL); CHECK(s.on == expect_on);

    /* device support; ticks to ms, the valid-bit mask and a narrow counter's wrap */
    r1_gpt_init(&s, "1", "1");
    CHECK(!r1_gpt_caps(&s, 0.0, 64) && !r1_gpt_caps(&s, 1.0, 0));
    CHECK(r1_gpt_caps(&s, 1.0, 64));
    CHECK(r1_gpt_ms(&s, 0, 1000000) == 1.0);
    r1_gpt_caps(&s, 2.0, 32);
    CHECK(r1_gpt_ms(&s, 0xFFFFFFF0ull, 0x10ull) == 0x20 * 2.0 / 1e6);
    CHECK(r1_gpt_ms(&s, 0x1FFFFFFF0ull, 0x100000010ull) == 0x20 * 2.0 / 1e6);   /* bits above 32 ignored */

    /* harvest rules (OLD gpt_harvest): backwards or > 1000 ms = bad, dropped */
    r1_gpt_init(&s, "1", "1"); r1_gpt_caps(&s, 1.0, 64);
    const unsigned long long f1[4] = { 1000000, 7000000, 9000000, 11000000 };   /* scene 6, up 2, busy 10 */
    const unsigned long long f2[4] = { 20000000, 24000000, 24000000, 26000000 }; /* scene 4, up 0, busy 6 */
    const unsigned long long back[4] = { 5, 4, 6, 7 };
    const unsigned long long slow[4] = { 0, 1, 2, 1001000001ull };
    CHECK(r1_gpt_frame(&s, f1, 1) && r1_gpt_frame(&s, f2, 1));
    CHECK(!r1_gpt_frame(&s, back, 1) && !r1_gpt_frame(&s, slow, 1) && !r1_gpt_frame(&s, f1, 0));
    CHECK(s.frames == 2 && s.bad == 3 && s.busy == 16.0 && s.busy_max == 10.0 && s.scene == 10.0 && s.up == 2.0);
    r1_gpt_state w = s;   /* a 32-bit counter wrapping inside a frame is fine */
    r1_gpt_caps(&w, 1.0, 32);
    const unsigned long long wrap[4] = { 0xFFF00000ull, 0xFFFF0000ull, 0x10000ull, 0x20000ull };
    CHECK(r1_gpt_frame(&w, wrap, 1) && w.frames == 3);

    /* the periodic line: the first call starts the interval; averages per frame; a fresh interval */
    CHECK(!r1_gpt_tick(&s, 100.0, line, sizeof line));
    CHECK(!r1_gpt_tick(&s, 1099.0, line, sizeof line));
    CHECK(r1_gpt_tick(&s, 1100.0, line, sizeof line));
    CHECK(strstr(line, "[gputime] 2 frames in 1.0 s: busy 8.00 ms avg (max 10.00), scene 5.00, upscaler 1.00, idle 492.00 ms/frame, GPU busy 2%, 3 bad\n") == line);
    CHECK(s.frames == 0 && s.bad == 0 && s.busy == 0.0 && s.t0_ms == 1100.0);
    CHECK(r1_gpt_tick(&s, 2100.0, line, sizeof line) && strstr(line, "[gputime] no frames timed in 1.0 s, 0 bad") == line);

    /* engine section, off: no pool, no stamps, no reads */
#ifdef _WIN32
    _putenv("RFOM_GPU_TIMING=0");
#endif
    s_r1_gpt.init = 0;
    if (!getenv("RFOM_GPU_TIMING") || atoi(getenv("RFOM_GPU_TIMING")) <= 0) {
        for (u32 i = 0; i < 6; i++) frame(i % 3, i & 1);
        r1_gpt_destroy();
        CHECK(!s_r1_gpt.on && m_pools == 0 && m_stamps == 0 && m_resets == 0 && m_reads == 0 && m_destroyed == 0);
    }
    /* on: one pool; Q0 top of pipe after the reset, Q1 / Q2 once per frame, Q3 last; read after the slot comes round */
#ifdef _WIN32
    _putenv("RFOM_GPU_TIMING=1");
    _putenv("RFOM_GPU_TIMING_SEC=1000");
#endif
    if (getenv("RFOM_GPU_TIMING") && atoi(getenv("RFOM_GPU_TIMING")) > 0) {
        memset(&s_r1_gpt, 0, sizeof s_r1_gpt); m_stamps = m_resets = m_reads = 0;
        frame(2, 1);
        CHECK(m_pools == 1 && m_resets == 1 && m_stamps == 4 && m_reads == 0);
        CHECK(m_q[0] == 8 && m_q[1] == 9 && m_q[2] == 10 && m_q[3] == 11);
        CHECK(m_stage[0] == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT && m_stage[3] == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        frame(0, 0);   /* no FSR: Q1 / Q2 just before Q3 */
        CHECK(m_stamps == 8 && m_q[4] == 0 && m_q[5] == 1 && m_q[6] == 2 && m_q[7] == 3 && m_reads == 0);
        memcpy(&m_ts[8], f1, sizeof f1);
        frame(2, 0);
        CHECK(m_reads == 1 && s_r1_gpt.frames == 1 && s_r1_gpt.busy == 10.0 && s_r1_gpt.up == 2.0);
        m_ready = VK_NOT_READY;
        frame(0, 1);
        CHECK(m_reads == 2 && s_r1_gpt.frames == 1 && s_r1_gpt.bad == 1);
        r1_gpt_destroy();
        frame(0, 0);   /* a slot whose frame was lost with the device is not read */
        CHECK(m_reads == 2 && m_destroyed == 1 && m_pools == 2);
        r1_gpt_destroy();
        /* no timestamp support: off for good, said once */
        memset(&s_r1_gpt, 0, sizeof s_r1_gpt); m_bits = 0; m_stamps = 0;
        frame(1, 1); frame(1, 1);
        CHECK(s_r1_gpt_dead && m_stamps == 0 && m_pools == 2);
    }

    /* the hooks in the generated encoder, once each, in eng_submit's order */
    if (argc > 2) {
        char* e = slurp(argv[2]);
        CHECK(e != NULL);
        if (e) {
            CHECK(count(e, "r1_gputime.h\"") == 1 && count(e, "#define R1_GPUTIME_ENGINE") == 1);
            CHECK(at(e, "r1_gputime.h\"", 0) < at(e, "int r1_fsr_vk_run(u32 color, u32 depth, int objmv_drawn);", 0));
            CHECK(count(e, "r1_gpt_harvest();   /* V2 A */") == 1 && count(e, "r1_gpt_begin();   /* V2 A */") == 1);
            CHECK(count(e, "r1_gpt_end();   /* V2 A */") == 1 && count(e, "r1_gpt_destroy();   /* V2 A */") == 1);
            CHECK(count(e, "{ r1_gpt_fsr_stamp(1); r1_fsr_vk_run(rsx_dlss_scene_color(), rsx_dlss_scene_depth(), r1_fsr_vk_mv_take()); r1_gpt_fsr_stamp(2); }") == 1);
            const long sub = at(e, "static void eng_submit(u32 present_surface, int wait)", 0),
                       wt = at(e, "fence_wait(s_slot_fence[s_slot]);", sub), hv = at(e, "r1_gpt_harvest();", sub),
                       rp = at(e, "vkResetCommandPool(s_dev, s_pool[s_slot], 0);", sub),
                       bg = at(e, "vkBeginCommandBuffer(s_cmd, &bi);", sub), rq = at(e, "vkCmdResetQueryPool(s_cmd, s_qpool[s_slot]", sub),
                       b0 = at(e, "r1_gpt_begin();", sub), en = at(e, "r1_gpt_end();", sub),
                       ec = at(e, "vkEndCommandBuffer(s_cmd);", sub), qs = at(e, "vkQueueSubmit(s_queue, 1, &si", sub),
                       ds = at(e, "r1_gpt_destroy();", 0), dd = at(e, "vkDestroyDevice(s_dev, NULL);", 0);
            CHECK(sub >= 0 && sub < wt && wt < hv && hv < rp && rp < bg && bg < rq && rq < b0 && b0 < en && en < ec && ec < qs);
            CHECK(at(e, "r1_gpt_fsr_stamp(1);", 0) < sub);   /* inside eng_encode_records, ahead of eng_submit */
            CHECK(ds >= 0 && ds < dd);
            free(e);
        }
    }
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_gputime: ok (%s)\n", expect_on ? "on" : "off");
    return 0;
}
