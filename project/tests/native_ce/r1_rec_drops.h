/* CE's Vulkan engine keeps at most ENG_MAX_RECORDS (8192) draw/clear/upload records per submit and
 * drops the rest, or a draw whose target object is gone, by counting s_dropped (rsx_vulkan_engine.c),
 * which nothing reports. Hooked at each submit (eng_submit, rsx_vulkan_encode.inc):
 *   - run.log: "[rsx engine/vulkan] n records dropped ..." when a submit dropped some, at most once a
 *     second (the count covers every drop since the last line);
 *   - at exit: total dropped, submits that dropped, and the most records one submit held;
 *   - RSX_REC_DROPS=0 turns both off. */
#ifndef R1_REC_DROPS_H
#define R1_REC_DROPS_H
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    unsigned last_total, total, submits_hit, peak, since_warn, warns;
    unsigned long long last_warn_ms;
    int on, init;
} r1_rd_state;

static int r1_rd_parse(const char* e) { return (e && e[0] == '0') ? 0 : 1; }

/* One submit: dropped_total = s_dropped (cumulative), recs = s_rec_count, now_ms = tick ms. */
static void r1_rd_note(r1_rd_state* s, unsigned dropped_total, unsigned recs, unsigned limit,
                       unsigned long long now_ms, FILE* log)
{
    const unsigned d = dropped_total - s->last_total;
    if (recs > s->peak) s->peak = recs;
    s->last_total = dropped_total;
    if (!d) return;
    s->total += d; s->submits_hit++; s->since_warn += d;
    if (s->warns && now_ms - s->last_warn_ms < 1000) return;
    fprintf(log, "[rsx engine/vulkan] %u records dropped (%u-record submit full, or no target); "
                 "%u in %u submits so far\n", s->since_warn, limit, s->total, s->submits_hit);
    s->since_warn = 0; s->last_warn_ms = now_ms; s->warns++;
}

static void r1_rd_exit(const r1_rd_state* s, unsigned limit, FILE* log)
{
    fprintf(log, "[rsx engine/vulkan] records dropped: %u in %u submits; peak %u records in one submit "
                 "(limit %u)\n", s->total, s->submits_hit, s->peak, limit);
}

#ifdef R1_RD_ENGINE
static r1_rd_state s_r1_rd;
static void r1_rd_atexit(void) { r1_rd_exit(&s_r1_rd, ENG_MAX_RECORDS, stderr); fflush(stderr); }
static void r1_rd_submit(unsigned dropped, unsigned recs)
{
    if (!s_r1_rd.init) {
        s_r1_rd.init = 1;
        s_r1_rd.on = r1_rd_parse(getenv("RSX_REC_DROPS"));
        if (s_r1_rd.on) atexit(r1_rd_atexit);
    }
    if (s_r1_rd.on) r1_rd_note(&s_r1_rd, dropped, recs, ENG_MAX_RECORDS, GetTickCount64(), stderr);
}
#endif
#endif
