#pragma once
#include <stdint.h>
#include <string.h>

typedef struct {
    uint64_t packet;
    uint32_t ordinal, noninc;
} R1Word;

typedef struct {
    uint32_t epoch, barrier, fp, dma, offset, base, vertex_offset, restart_on, restart;
} R1DrawKey;

typedef struct {
    R1Word word;
    R1DrawKey key;
    uint32_t generation, seq, end;
    int valid;
} R1Anchor;

typedef struct {
    uint64_t callbacks, unknown_words, attempts, success, eligible, cross, gap, unknown_success;
    uint64_t failures, flushes, restarts, state_changes, generation_changes;
} R1ContinuationCounts;

typedef struct {
    R1Anchor draw;
    uint32_t first;
    int attempted, extended, opened, flushed, restart_hit;
} R1Observation;

typedef struct {
    int enabled;
    uint64_t serial;
    R1Word current;
    R1Anchor previous;
    R1ContinuationCounts counts;
    R1Observation* active;
} R1Continuations;

static inline void r1_cont_reset(R1Continuations* p)
{
    memset(&p->counts, 0, sizeof p->counts);
    p->previous.valid = 0;
    p->current.packet = 0;
    p->active = NULL;
}

static inline void r1_cont_finish(R1Continuations* p, R1Observation* o, uint32_t gen, uint32_t seq)
{
    R1ContinuationCounts* c = &p->counts;
    const R1Anchor* prev = &p->previous;
    const R1Word w = o->draw.word;
    const int changed = prev->valid && o->draw.valid &&
        memcmp(&prev->key, &o->draw.key, sizeof prev->key) != 0;
    const int moved = o->draw.generation != gen || (prev->valid && prev->generation != gen);
    c->callbacks++;
    c->unknown_words += !w.packet;
    c->state_changes += changed;
    c->generation_changes += moved;
    c->flushes += o->flushed;
    c->restarts += o->restart_hit;
    c->attempts += o->attempted;
    c->failures += o->attempted && !o->extended;
    if (o->extended) {
        c->success++;
        if (!prev->valid || !o->draw.valid || !prev->word.packet || !w.packet ||
            prev->seq != seq || prev->end != o->first || moved || o->flushed)
            c->unknown_success++;
        else if (prev->word.packet != w.packet)
            c->cross++;
        else if (!changed && !o->restart_hit && w.noninc && prev->word.noninc &&
                 prev->word.ordinal + 1 == w.ordinal)
            c->eligible++;
        else
            c->gap++;
    }
    /* Only an actual open or extension establishes the next word's provenance. */
    o->draw.valid = o->draw.valid && (o->opened || o->extended);
    o->draw.generation = gen;
    o->draw.seq = seq;
    p->previous = o->draw;
    p->active = NULL;
}
