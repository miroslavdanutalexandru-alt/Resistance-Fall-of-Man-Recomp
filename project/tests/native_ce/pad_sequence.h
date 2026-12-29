#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    unsigned samples;
    uint8_t lx, ly, rx, ry;
} PadStep;

typedef struct {
    unsigned port;
    uint32_t player, controller;
    const PadStep *steps;
    size_t count;
} PadTrack;

typedef struct {
    PadTrack track[2];
    size_t index[2];
    unsigned used[2];
    uint64_t delivered[2];
    int armed;
} PadSequence;

static int pad_sequence_arm(PadSequence *seq, PadTrack a, PadTrack b)
{
    if (seq->armed || a.port > 1 || b.port > 1 || a.port == b.port ||
        !a.player || !b.player || a.player == b.player ||
        !a.controller || !b.controller || a.controller == b.controller)
        return 0;
    PadSequence next = {0};
    next.track[a.port] = a;
    next.track[b.port] = b;
    for (unsigned port = 0; port < 2; ++port) {
        const PadTrack *t = &next.track[port];
        if (t->count && !t->steps) return 0;
        for (size_t i = 0; i < t->count; ++i)
            if (!t->steps[i].samples) return 0;
    }
    next.armed = 1;
    *seq = next;
    return 1;
}

/* Serialized fixture: prepare after freshness filtering, commit after the report copy. */
static int pad_sequence_prepare(const PadSequence *seq, unsigned port, uint32_t player,
                                uint32_t controller, int len, unsigned short *buttons)
{
    if (!seq->armed || port > 1 || len < 8 || len > CELL_PAD_MAX_CODES) return 0;
    const PadTrack *t = &seq->track[port];
    const int bound = t->player == player && t->controller == controller;
    const PadStep neutral = {1, 128, 128, 128, 128};
    const PadStep *s = bound && seq->index[port] < t->count
        ? &t->steps[seq->index[port]] : &neutral;
    buttons[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X] = s->lx;
    buttons[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y] = s->ly;
    buttons[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X] = s->rx;
    buttons[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y] = s->ry;
    return bound;
}

static void pad_sequence_commit(PadSequence *seq, unsigned port)
{
    ++seq->delivered[port];
    const PadTrack *t = &seq->track[port];
    if (seq->index[port] < t->count &&
        ++seq->used[port] == t->steps[seq->index[port]].samples) {
        ++seq->index[port];
        seq->used[port] = 0;
    }
}
