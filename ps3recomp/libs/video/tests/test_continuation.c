#include "../r1_continuation.h"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed at %d\n", __LINE__); return 1; } } while (0)

static R1Observation word(uint64_t packet, uint32_t ordinal, uint32_t first)
{
    R1Observation o = {0};
    o.draw.word = (R1Word){packet, ordinal, 1};
    o.draw.valid = 1;
    o.draw.generation = 3;
    o.first = first;
    o.draw.end = first + 256;
    o.attempted = o.extended = 1;
    return o;
}

int main(void)
{
    R1Continuations p = {0};
    R1ContinuationCounts* c = &p.counts;
    R1Observation o = word(9, 0, 0);
    o.attempted = o.extended = 0;
    o.opened = 1;
    r1_cont_finish(&p, &o, 3, 42);
    o = word(9, 1, 256);
    r1_cont_finish(&p, &o, 3, 42);
    CHECK(c->eligible == 1 && c->attempts == 1);
    o = word(10, 0, 512);
    r1_cont_finish(&p, &o, 3, 42);
    CHECK(c->cross == 1);
    o = word(10, 2, 768);
    r1_cont_finish(&p, &o, 3, 42);
    o = word(10, 3, 1024);
    o.draw.key.offset = 12;
    r1_cont_finish(&p, &o, 3, 42);
    CHECK(c->gap == 2 && c->state_changes == 1);
    o = word(10, 4, 1280);
    o.extended = 0;
    o.restart_hit = 1;
    r1_cont_finish(&p, &o, 3, 42);
    CHECK(c->failures == 1 && c->restarts == 1 && !p.previous.valid);
    o = word(0, 0, 1536);
    r1_cont_finish(&p, &o, 3, 43);
    CHECK(c->unknown_words == 1 && c->unknown_success == 1);
    o = word(11, 0, 1792);
    o.flushed = o.opened = 1;
    o.extended = o.attempted = 0;
    r1_cont_finish(&p, &o, 4, 44);
    CHECK(c->flushes == 1 && c->generation_changes == 1);
    CHECK(c->success == c->eligible + c->cross + c->gap + c->unknown_success);
    CHECK(c->attempts == c->success + c->failures);
    p.serial = 11;
    p.current = o.draw.word;
    r1_cont_reset(&p);
    CHECK(!p.previous.valid && !p.current.packet && !c->callbacks && p.serial == 11);
    o = word(11, 1, 2048);
    o.draw.generation = 4;
    r1_cont_finish(&p, &o, 4, 44);
    CHECK(c->unknown_success == 1 && !c->eligible);
    o = word(11, 2, 2304);
    o.draw.generation = 4;
    r1_cont_finish(&p, &o, 4, 45);
    CHECK(c->unknown_success == 2 && !c->eligible);
    return 0;
}
