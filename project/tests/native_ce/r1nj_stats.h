/* R1_NJ_STATS: native SPU job kernel counters and WWS job run times.
 *
 * Bit 40 of g_r1_native_jobs (R1_NJ_STATS=1/0; on by default when RFOM_BENCH
 * is set). Each SPU host thread counts into its own slot (no shared writes);
 * the bench summary sums the slots (r1nj_stats_dump in the generated
 * spu_channels.c, ce_spu.cmake):
 *   - per kernel bit: entries that ran native vs the lifted body
 *   - igGeomCullClip bulk passes: calls, declines by reason, iterations
 *   - per job module image: WWS jobs, run time from the job branch-in
 *     (r0 = 0x2AA0) to its return to the policy module at 0x2AA0
 * Included by r1_native_jobs.h (kernels) and the generated spu_channels.c. */
#ifndef R1NJ_STATS_H
#define R1NJ_STATS_H

#define R1NJ_STATS_BIT 40
#define R1NJ_JOB_IMGS 24

typedef struct r1nj_job_img {
    int img;
    unsigned long long n, ticks, max;
} r1nj_job_img;

typedef struct r1nj_stats {
    unsigned long long nat[16], lift[16];
    unsigned long long b42_calls, b42_iters, b42_decl[5];   /* decl: short, regs, direct, stop0, off */
    unsigned long long b44_calls, b44_iters, b44_runs;
    int img9, img10;                                         /* resident image of the 6dc2 kernels */
    long long job_t0;                                        /* QPC at the open job's branch-in, 0 = none */
    unsigned long long job_ret, job_cut;                     /* closed by the 0x2AA0 return / by the next job */
    r1nj_job_img job[R1NJ_JOB_IMGS];
    char pad[64];
} r1nj_stats;

extern SPU_THREAD_LOCAL r1nj_stats* g_r1nj_tls;
r1nj_stats* r1nj_stats_slot(void);
static inline r1nj_stats* r1nj_sp(void)
{
    r1nj_stats* p = g_r1nj_tls;
    return __builtin_expect(p != 0, 1) ? p : r1nj_stats_slot();
}
#endif
