/* V2 part A: OLD RFOM_GPU_TIMING "[gputime]" lines (rsx_d3d12_backend.c gpt_log_on / gpt_on /
 * gpt_harvest / gpt_stamp, 2698-2790) for the CE Vulkan engine.
 *
 * CE records one command buffer per frame (eng_submit, one per command slot). With RFOM_GPU_TIMING=1
 * each slot gets 4 timestamps: Q0 after vkBeginCommandBuffer (top of pipe), Q1 / Q2 around the FSR
 * GPU half (r1_fsr_vk_run; frames without it write both just before Q3), Q3 before
 * vkEndCommandBuffer. They are read after the slot's existing timeline wait, before its reuse, so
 * reading never stalls (64-bit, no WAIT flag: not ready = counted bad). OLD's harvest rules: a frame
 * whose stamps go backwards or span more than 1000 ms is counted bad and dropped. busy = Q3 - Q0,
 * scene = Q1 - Q0, upscaler = Q2 - Q1; every RFOM_GPU_TIMING_SEC (default 5) one line with the
 * averages, the busiest frame and the GPU busy share of the wall time. Off (default, OLD): no query
 * pool, no stamps. OLD's RSX_DYN_RES consumer (parts B / C) is not ported. */
#ifndef R1_GPUTIME_H
#define R1_GPUTIME_H
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define R1_GPT_Q 4

typedef struct {
    int init, on;             /* RFOM_GPU_TIMING > 0 */
    double sec;               /* RFOM_GPU_TIMING_SEC (default 5) */
    double period_ns;         /* VkPhysicalDeviceLimits::timestampPeriod */
    unsigned bits;            /* the queue family's timestampValidBits */
    double t0_ms;             /* this interval's start (CPU clock) */
    double busy, scene, up, busy_max;
    unsigned frames, bad;
} r1_gpt_state;

static void r1_gpt_init(r1_gpt_state* s, const char* on, const char* sec)
{
    memset(s, 0, sizeof *s);
    s->init = 1;
    s->on = (on && atoi(on) > 0) ? 1 : 0;
    s->sec = (sec && atof(sec) > 0.0) ? atof(sec) : 5.0;
}

/* The device's timestamp support: 0 = none (the timing turns itself off). */
static int r1_gpt_caps(r1_gpt_state* s, double period_ns, unsigned valid_bits)
{
    if (!(period_ns > 0.0) || valid_bits == 0) return 0;
    s->period_ns = period_ns; s->bits = valid_bits > 64 ? 64 : valid_bits;
    return 1;
}

/* b - a in ms; ticks masked to the valid bits (a counter narrower than 64 bits may wrap once). */
static double r1_gpt_ms(const r1_gpt_state* s, unsigned long long a, unsigned long long b)
{
    const unsigned long long m = s->bits >= 64 ? ~0ull : ((1ull << s->bits) - 1ull);
    return (double)((b - a) & m) * s->period_ns / 1e6;
}

/* One slot's 4 stamps (ok = all available). Returns 1 when added, 0 when counted bad. */
static int r1_gpt_frame(r1_gpt_state* s, const unsigned long long ts[R1_GPT_Q], int ok)
{
    if (!ok) { s->bad++; return 0; }
    const unsigned long long m = s->bits >= 64 ? ~0ull : ((1ull << s->bits) - 1ull);
    double d[R1_GPT_Q - 1];
    for (int i = 0; i + 1 < R1_GPT_Q; i++) {
        const unsigned long long a = ts[i] & m, b = ts[i + 1] & m;
        /* backwards: only a wrap of a narrow counter is allowed */
        if (b < a && s->bits >= 64) { s->bad++; return 0; }
        d[i] = r1_gpt_ms(s, a, b);
        if (d[i] > 1000.0) { s->bad++; return 0; }
    }
    const double busy = d[0] + d[1] + d[2];
    if (busy > 1000.0) { s->bad++; return 0; }
    s->busy += busy; s->scene += d[0]; s->up += d[1];
    if (busy > s->busy_max) s->busy_max = busy;
    s->frames++;
    return 1;
}

/* Every s->sec seconds: the "[gputime]" line into out (returns 1) and a new interval. */
static int r1_gpt_tick(r1_gpt_state* s, double now_ms, char* out, size_t n)
{
    if (s->t0_ms <= 0.0) { s->t0_ms = now_ms > 0.0 ? now_ms : 1.0; return 0; }
    const double wall = now_ms - s->t0_ms;
    if (wall < s->sec * 1000.0) return 0;
    if (s->frames) {
        const double f = (double)s->frames;
        snprintf(out, n, "[gputime] %u frames in %.1f s: busy %.2f ms avg (max %.2f), scene %.2f, upscaler %.2f, idle %.2f ms/frame, GPU busy %.0f%%, %u bad\n",
                 s->frames, wall / 1000.0, s->busy / f, s->busy_max, s->scene / f, s->up / f,
                 wall / f - s->busy / f > 0.0 ? wall / f - s->busy / f : 0.0, 100.0 * s->busy / wall, s->bad);
    } else {
        snprintf(out, n, "[gputime] no frames timed in %.1f s, %u bad\n", wall / 1000.0, s->bad);
    }
    s->t0_ms = now_ms;
    s->busy = s->scene = s->up = s->busy_max = 0.0;
    s->frames = s->bad = 0;
    return 1;
}

#ifdef R1_GPUTIME_ENGINE
/* Engine side: the encoder's statics (s_dev, s_phys, s_qfam, s_props, s_cmd, s_slot). */
static r1_gpt_state s_r1_gpt;
static VkQueryPool s_r1_gpt_pool;
static int s_r1_gpt_dead;                         /* no timestamps on this device */
static unsigned char s_r1_gpt_armed[ENG_SLOTS_MAX]; /* the slot's last frame wrote all 4 stamps */
static int s_r1_gpt_open, s_r1_gpt_fsr;           /* this frame: Q0 written; Q1 / Q2 written */
static PFN_vkCmdWriteTimestamp r1_gpt_write_ts;
static PFN_vkGetQueryPoolResults r1_gpt_results;

static double r1_gpt_now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    return f.QuadPart ? (double)t.QuadPart * 1000.0 / (double)f.QuadPart : 0.0;
#else
    return 0.0;
#endif
}

/* The pool, made the first time it is needed; 0 = timing off. */
static int r1_gpt_ready(void)
{
    if (!s_r1_gpt.init) {
        r1_gpt_init(&s_r1_gpt, getenv("RFOM_GPU_TIMING"), getenv("RFOM_GPU_TIMING_SEC"));
        if (s_r1_gpt.on) fprintf(stderr, "[gputime] on: frame / scene / upscaler GPU time, every %g s\n", s_r1_gpt.sec);
    }
    if (!s_r1_gpt.on || s_r1_gpt_dead || !s_dev) return 0;
    if (s_r1_gpt_pool) return 1;
    u32 nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(s_phys, &nq, NULL);
    VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(s_phys, &nq, qp);
    r1_gpt_write_ts = (PFN_vkCmdWriteTimestamp)vkGetDeviceProcAddr(s_dev, "vkCmdWriteTimestamp");
    r1_gpt_results = (PFN_vkGetQueryPoolResults)vkGetDeviceProcAddr(s_dev, "vkGetQueryPoolResults");
    VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = ENG_SLOTS_MAX * R1_GPT_Q;
    if (s_qfam >= nq || !r1_gpt_caps(&s_r1_gpt, (double)s_props.limits.timestampPeriod, qp[s_qfam].timestampValidBits) ||
        !r1_gpt_write_ts || !r1_gpt_results || vkCreateQueryPool(s_dev, &qi, NULL, &s_r1_gpt_pool) != VK_SUCCESS) {
        fprintf(stderr, "[gputime] GPU timing unavailable\n");
        s_r1_gpt_dead = 1; s_r1_gpt_pool = VK_NULL_HANDLE;
        return 0;
    }
    return 1;
}

/* After vkBeginCommandBuffer: reset the slot's 4 queries, Q0. */
static void r1_gpt_begin(void)
{
    s_r1_gpt_open = s_r1_gpt_fsr = 0;
    s_r1_gpt_armed[s_slot] = 0;
    if (!r1_gpt_ready()) return;
    vkCmdResetQueryPool(s_cmd, s_r1_gpt_pool, s_slot * R1_GPT_Q, R1_GPT_Q);
    r1_gpt_write_ts(s_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s_r1_gpt_pool, s_slot * R1_GPT_Q);
    s_r1_gpt_open = 1;
}
/* Q1 (before the FSR GPU half, the first one of the frame) / Q2 (after it). */
static void r1_gpt_fsr_stamp(int q)
{
    if (!s_r1_gpt_open || (q == 1 && s_r1_gpt_fsr) || (q == 2 && s_r1_gpt_fsr != 1)) return;
    r1_gpt_write_ts(s_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_r1_gpt_pool, s_slot * R1_GPT_Q + (u32)q);
    s_r1_gpt_fsr = q;
}
/* Before vkEndCommandBuffer: Q1 / Q2 if no FSR ran, Q3. */
static void r1_gpt_end(void)
{
    if (!s_r1_gpt_open) return;
    if (s_r1_gpt_fsr == 0) r1_gpt_fsr_stamp(1);
    if (s_r1_gpt_fsr == 1) r1_gpt_fsr_stamp(2);
    r1_gpt_write_ts(s_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_r1_gpt_pool, s_slot * R1_GPT_Q + 3);
    s_r1_gpt_armed[s_slot] = 1;
    s_r1_gpt_open = 0;
}
/* After the slot's timeline wait: its last frame's stamps (done, so no stall), then maybe a line. */
static void r1_gpt_harvest(void)
{
    if (!s_r1_gpt_pool || !s_r1_gpt_armed[s_slot]) return;
    s_r1_gpt_armed[s_slot] = 0;
    unsigned long long ts[R1_GPT_Q] = {0};
    const VkResult r = r1_gpt_results(s_dev, s_r1_gpt_pool, s_slot * R1_GPT_Q, R1_GPT_Q, sizeof ts, ts,
                                      sizeof ts[0], VK_QUERY_RESULT_64_BIT);
    r1_gpt_frame(&s_r1_gpt, ts, r == VK_SUCCESS);
    char line[256];
    if (r1_gpt_tick(&s_r1_gpt, r1_gpt_now_ms(), line, sizeof line)) fputs(line, stderr);
}
static void r1_gpt_destroy(void)
{
    if (s_r1_gpt_pool) vkDestroyQueryPool(s_dev, s_r1_gpt_pool, NULL);
    s_r1_gpt_pool = VK_NULL_HANDLE;
    memset(s_r1_gpt_armed, 0, sizeof s_r1_gpt_armed);
}
#endif
#endif
