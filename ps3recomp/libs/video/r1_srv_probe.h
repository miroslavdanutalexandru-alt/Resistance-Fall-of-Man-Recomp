#pragma once
#include <stdint.h>
#include <string.h>

/* Included after SrvStage. Entries only describe writes; never return a GPU handle. */
typedef struct {
    uint32_t mask, count, next;
    SrvStage units[RSX_UNITS];
} R1SrvEntry;

typedef struct {
    uint64_t batches, staged, adjacent, writes, jobs, hits, saved_writes, saved_jobs;
    double prepass, join;
    const void *heap, *table;
    uint32_t submit, parity, last, used;
    uint32_t heads[4096];
    R1SrvEntry entries[MAX_DRAWS];
} R1SrvProbe;

static void r1_srv_begin(R1SrvProbe* p, uint32_t submit, uint32_t parity,
                         const void* heap, const void* table)
{
    p->submit = submit;
    p->parity = parity;
    p->heap = heap;
    p->table = table;
    p->used = 0;
    memset(p->heads, 0, sizeof p->heads);
}

static void r1_srv_observe(R1SrvProbe* p, uint32_t submit, uint32_t parity,
                           const void* heap, const void* table, uint32_t draw,
                           uint32_t mask, const SrvStage* units, uint32_t n,
                           int adjacent, int queued)
{
    if (p->submit != submit || p->parity != parity || p->heap != heap ||
        p->table != table || (p->used && draw <= p->last))
        r1_srv_begin(p, submit, parity, heap, table);
    p->last = draw;
    ++p->staged;
    if (adjacent) { ++p->adjacent; return; }
    if (!n || n > RSX_UNITS) return;
    p->writes += n;
    if (queued) p->jobs += n;
    uintptr_t hash = mask;
    for (uint32_t i = 0; i < n; ++i)
        hash = hash * 16777619u ^ ((uintptr_t)units[i].res >> 4) ^ units[i].mapping;
    uint32_t* head = &p->heads[(hash ^ (hash >> 16)) & 4095u];
    for (uint32_t link = *head; link; ) {
        const R1SrvEntry* e = &p->entries[link - 1];
        link = e->next;
        if (e->mask != mask || e->count != n) continue;
        uint32_t i = 0;
        for (; i < n; ++i) {
            const SrvStage *a = &e->units[i], *b = &units[i];
            if (a->res != b->res || a->fmt != b->fmt || a->mapping != b->mapping ||
                a->cube != b->cube || a->unit != b->unit) break;
        }
        if (i == n) {
            ++p->hits;
            p->saved_writes += n;
            if (queued) p->saved_jobs += n;
            return;
        }
    }
    if (p->used == MAX_DRAWS) return;
    R1SrvEntry* e = &p->entries[p->used++];
    e->mask = mask;
    e->count = n;
    e->next = *head;
    memcpy(e->units, units, n * sizeof *units);
    *head = p->used;
}
