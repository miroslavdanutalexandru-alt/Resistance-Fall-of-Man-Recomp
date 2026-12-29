#include <stdio.h>
#define MAX_DRAWS 16
#define RSX_UNITS 2
typedef struct { void* res; unsigned fmt, mapping; int cube; unsigned unit; } SrvStage;
#include "../r1_srv_probe.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
    R1SrvProbe p = {0};
    int heap, table, other, texture;
    SrvStage a[] = {{&texture, 1, 2, 0, 0}, {NULL, 3, 4, 0, 1}};
    SrvStage b[] = {a[0], a[1]};
    b[1].cube = 1;  /* Same hash, different descriptor. */
    r1_srv_begin(&p, 1, 0, &heap, &table);
    r1_srv_observe(&p, 1, 0, &heap, &table, 0, 3, a, 2, 0, 1);
    r1_srv_observe(&p, 1, 0, &heap, &table, 1, 3, b, 2, 0, 1);
    CHECK(!p.hits);
    r1_srv_observe(&p, 1, 0, &heap, &table, 2, 3, a, 2, 0, 1);
    r1_srv_observe(&p, 1, 0, &heap, &table, 3, 3, a, 2, 1, 1);
    CHECK(p.staged == 4 && p.adjacent == 1 && p.hits == 1);
    CHECK(p.jobs == 6 && p.writes == 6 && p.saved_jobs == 2 && p.saved_writes == 2);
    r1_srv_observe(&p, 1, 0, &heap, &table, 4, 3, b, 2, 0, 0);
    CHECK(p.hits == 2 && p.saved_writes == 4 && p.saved_jobs == 2 && p.jobs == 6);
    r1_srv_observe(&p, 1, 0, &heap, &table, 5, 1, a, 2, 0, 1);
    r1_srv_observe(&p, 1, 0, &heap, &table, 6, 3, a, 1, 0, 1);
    a[0].fmt++;
    r1_srv_observe(&p, 1, 0, &heap, &table, 7, 3, a, 2, 0, 1);
    a[0].fmt--;
    CHECK(p.hits == 2);
    r1_srv_observe(&p, 2, 0, &heap, &table, 8, 3, a, 2, 0, 1);
    r1_srv_observe(&p, 2, 1, &heap, &table, 9, 3, a, 2, 0, 1);
    r1_srv_observe(&p, 2, 1, &other, &table, 10, 3, a, 2, 0, 1);
    r1_srv_observe(&p, 2, 1, &other, &heap, 11, 3, a, 2, 0, 1);
    r1_srv_observe(&p, 2, 1, &other, &heap, 0, 3, a, 2, 0, 1);
    r1_srv_begin(&p, 2, 1, &other, &heap);
    r1_srv_observe(&p, 2, 1, &other, &heap, 1, 3, a, 2, 0, 1);
    CHECK(p.hits == 2 && p.used == 1);
    return 0;
}
