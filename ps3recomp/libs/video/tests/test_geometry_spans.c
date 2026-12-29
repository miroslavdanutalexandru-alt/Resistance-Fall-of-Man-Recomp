#include "../r1_geometry_spans.h"
#include "../r1_gpu_indices.h"
#include <stdio.h>
#include <windows.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static r1_geometry_spans spans;
typedef struct {
    HANDLE start;
    const uint32_t* indices;
    unsigned base, lo, n;
    uint32_t out[R1_SPAN_SIZE];
} job;

static DWORD WINAPI convert(void* arg)
{
    job* j = arg;
    if (WaitForSingleObject(j->start, 5000) != WAIT_OBJECT_0) return 1;
    for (unsigned i = 0; i < j->n; ++i) j->out[i] = j->base + j->lo + j->indices[i];
    return 0;
}

static int gpu_indices(void)
{
    static r1_gpu_indices table;
    static uint32_t ring[3 * R1_GPU_INDEX_MAX + 3 * (R1_GPU_INDEX_SLOTS + 2)];
    const unsigned n = R1_GPU_INDEX_MAX;
    unsigned staged = r1_gpu_index_limit(1, 0, 256);
    for (unsigned b = 0; b < n; b += 256) {
        uint32_t* part = r1_gpu_index_append(&table, ring, b, 256, &staged);
        for (unsigned j = 0; j < 256; ++j) part[j] = (b + j) % 7;
    }
    CHECK(staged && r1_gpu_index_seal(&table, ring, 1, 0, 0, n) == 0);
    ring[n] = 99;
    CHECK(r1_gpu_index_seal(&table, ring, 1, 0, n, n) == 0 && ring[n] == 99);
    table.pending[257] ^= 1;
    CHECK(r1_gpu_index_seal(&table, ring, 1, 0, n, n) == n);
    CHECK(ring[257] != ring[n + 257]);
    CHECK(r1_gpu_index_append(&table, ring + 2*n, n, 1, &staged) == ring + 3*n);
    CHECK(!staged && !memcmp(ring + 2*n, ring + n, n * sizeof *ring));
    CHECK(r1_gpu_index_seal(&table, ring, 2, 0, 2*n, n) == 2*n);
    staged = r1_gpu_index_limit(1, 0, 3);
    uint32_t* failed = r1_gpu_index_append(&table, ring + 3*n, 3, 2, &staged);
    failed[0] = 99; /* restart rejected after one speculative write */
    CHECK(r1_gpu_index_seal(&table, ring, 2, 0, 3*n, 3) == 3*n);
    CHECK(ring[3*n + 3] == 0);
    CHECK(r1_gpu_index_seal(&table, ring, 2, 1, 3*n + 3, 3) == 3*n + 3);
    for (unsigned i = 1; i <= R1_GPU_INDEX_SLOTS; ++i) {
        table.pending[1] = i + 100;
        const unsigned first = 3*n + 3 + i*3;
        CHECK(r1_gpu_index_seal(&table, ring, 2, 1, first, 3) == first);
        CHECK(ring[first + 1] == i + 100);
    }
    CHECK(table.used == R1_GPU_INDEX_SLOTS);
    static uint32_t large[R1_GEO_INDEX_MAX + 1];
    CHECK(!r1_gpu_index_limit(1, 0, n + 1));
    CHECK(!r1_gpu_index_limit(1, 1, R1_GEO_INDEX_MAX + 1));
    staged = r1_gpu_index_limit(0, 1, 256);
    for (unsigned i = 0; i < R1_GEO_INDEX_MAX; i += 256) {
        uint32_t* part = r1_gpu_index_append(&table, large, i, 256, &staged);
        CHECK(staged && part == table.pending + i);
        for (unsigned j = 0; j < 256; ++j) part[j] = i + j;
    }
    CHECK(r1_gpu_index_append(&table, large, R1_GEO_INDEX_MAX, 1, &staged) == large + R1_GEO_INDEX_MAX);
    CHECK(!staged);
    for (unsigned i = 0; i < R1_GEO_INDEX_MAX; ++i) CHECK(large[i] == i);
    return 0;
}

int main(void)
{
    CHECK(!gpu_indices());
    uint32_t input[R1_SPAN_SIZE + 13];
    for (unsigned i = 0; i < R1_SPAN_SIZE; ++i) input[i] = i;
    for (unsigned i = 0; i < 13; ++i) input[R1_SPAN_SIZE + i] = 37 + i;
    int shared;
    const uint32_t* full = r1_span_acquire(&spans, input, R1_SPAN_SIZE, &shared);
    CHECK(full && !shared && full != input);
    CHECK(r1_span_acquire(&spans, input, R1_SPAN_SIZE, &shared) == full && shared);
    const uint32_t* tail = r1_span_acquire(&spans, input + R1_SPAN_SIZE, 13, &shared);
    CHECK(shared && tail == full + 37);
    HANDLE start = CreateEventA(NULL, TRUE, FALSE, NULL);
    CHECK(start);
    job jobs[] = {{start, full, 7, 11, R1_SPAN_SIZE}, {start, tail, 300, 23, 13}};
    HANDLE workers[2];
    for (int i = 0; i < 2; ++i) {
        workers[i] = CreateThread(NULL, 0, convert, &jobs[i], 0, NULL);
        CHECK(workers[i]);
    }
    input[38] ^= 1;
    CHECK(r1_span_acquire(&spans, input, R1_SPAN_SIZE, &shared) != full && !shared);
    r1_span_drain(&spans, 2);
    CHECK(spans.count == 2);
    for (unsigned i = 2; i < R1_SPAN_LIMIT; ++i) {
        input[0] = 5000 + i;
        CHECK(r1_span_acquire(&spans, input, 13, &shared) && !shared);
    }
    input[0] = UINT32_MAX;
    CHECK(!r1_span_acquire(&spans, input, 13, &shared) && !shared);
    uint32_t* private_indices = r1_span_private_copy(input, 13);
    CHECK(private_indices && private_indices != input && !memcmp(private_indices, input, 13 * sizeof *input));
    CHECK(!r1_span_acquire(NULL, input, 13, &shared));
    CHECK(!r1_span_acquire(&spans, input, R1_SPAN_SIZE + 1, &shared));
    memset(input, 0, sizeof input);
    CHECK(private_indices[0] == UINT32_MAX && private_indices[12] == 12);
    free(private_indices);
    SetEvent(start);
    CHECK(WaitForMultipleObjects(2, workers, TRUE, 5000) == WAIT_OBJECT_0);
    for (int i = 0; i < 2; ++i) {
        for (unsigned k = 0; k < jobs[i].n; ++k)
            CHECK(jobs[i].out[k] == k + (i ? 360u : 18u));
        CloseHandle(workers[i]);
    }
    CloseHandle(start);
    r1_span_drain(&spans, 0);
    CHECK(!spans.count);
    CHECK(r1_span_acquire(&spans, input, 13, &shared) == full && !shared && full[12] == 0);
    uint32_t unsorted[] = {81, 4, 29, 7, 1, 33};
    const uint32_t* sequence = r1_span_acquire(&spans, unsorted, 6, &shared);
    CHECK(sequence && !shared);
    CHECK(r1_span_acquire(&spans, unsorted + 2, 4, &shared) == sequence + 2 && shared);
    unsorted[3] = 9;
    CHECK(r1_span_acquire(&spans, unsorted + 2, 4, &shared) && !shared && sequence[3] == 7);
    return 0;
}
