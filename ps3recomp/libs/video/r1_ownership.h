#ifndef R1_OWNERSHIP_H
#define R1_OWNERSHIP_H

#include <stdint.h>
#include "r1_continuation.h"
extern __declspec(thread) R1Continuations r1_cont;

typedef struct {
    uint64_t fifo, words, state, state_words, transforms, quick_scalar, slow;
    uint64_t banks, sparse, shadow, cold, written, skipped;
    uint64_t index_jobs, index_shared, index_bytes, index_fallback;
    uint64_t gpu_index_checks, gpu_index_hits, gpu_index_bytes;
    uint64_t geo_candidates, geo_matches, geo_reuses, geo_skipped;
    uint64_t geo_resident_uploads, geo_resident_hits, geo_resident_full;
    uint64_t packet_hits, packet_fills;
    uint64_t quick_runs, quick_run_words;
    uint64_t index_packets, index_words;
} r1_producer_counts;

extern __declspec(thread) r1_producer_counts r1_producer;

#ifdef RSX_MT_REPLAY_H

typedef struct {
    uint64_t batches, draws, split, early, early_draws, sealed, chunks, workers, fallback_events, retries, dropped;
    uint64_t content_checks, content_hits, content_bytes;
} r1_render_counts;

/* Batches belong to the window containing submission, not worker start. */
static inline void r1_count_submit(r1_render_counts* out, uint64_t draws,
                                   const rsx_mtr_rp_stats* prev, const rsx_mtr_rp_stats* now)
{
    out->batches++;
    out->draws += draws;
    if (!now) return;
    out->split += now->draws_split - prev->draws_split;
    out->early += now->early_runs - prev->early_runs;
    out->early_draws += now->early_draws - prev->early_draws;
    out->sealed += now->sealed_chunks - prev->sealed_chunks;
    out->chunks += now->chunks - prev->chunks;
    out->workers += now->chunks_by_workers - prev->chunks_by_workers;
    out->fallback_events += now->fallbacks - prev->fallbacks;
    out->retries += now->rerecorded - prev->rerecorded;
    out->dropped += now->dropped - prev->dropped;
}

#endif
#endif
