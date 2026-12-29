#pragma once
#include <stdint.h>

enum {
    R1_RP_IDLE, R1_RP_INDEXED, R1_RP_ARRAYS, R1_RP_FLUSH, R1_RP_EXTEND,
    R1_RP_FINALIZE, R1_RP_BEGIN, R1_RP_DECODE, R1_RP_CPU, R1_RP_FILL,
    R1_RP_CONSTANTS, R1_RP_COUNT
};

typedef struct {
    uint64_t ticks[R1_RP_COUNT], last;
    int phase, invalid;
} R1RecordProfile;

/* Charge only the innermost phase. Finalization also runs outside draw calls. */
static inline int r1_rp_enter(R1RecordProfile* p, int phase, uint64_t now)
{
    const int parent = p->phase;
    if (!parent && phase != R1_RP_INDEXED && phase != R1_RP_ARRAYS) return -1;
    if (parent) {
        if (now < p->last) p->invalid = 1;
        else p->ticks[parent] += now - p->last;
    }
    p->phase = phase;
    p->last = now;
    return parent;
}

static inline void r1_rp_leave(R1RecordProfile* p, int parent, uint64_t now)
{
    if (parent < 0) return;
    if (now < p->last) p->invalid = 1;
    else p->ticks[p->phase] += now - p->last;
    p->phase = parent;
    p->last = now;
}
