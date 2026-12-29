#include "../r1_texture_lifetime.h"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static void release(void *resource)
{
    ++*(int *)resource;
}

int main(void)
{
    r1_texture_pool pool = {0};
    int refs[R1_TEXTURE_CAPACITY + 1] = {0};
    r1_texture_shape shape = {128, 128, 28, 1, 1};
    const r1_texture_shape incompatible[] = {
        {64, 128, 28, 1, 1}, {128, 64, 28, 1, 1}, {128, 128, 29, 1, 1},
        {128, 128, 28, 2, 1}, {128, 128, 28, 1, 6}
    };
    CHECK(!r1_texture_retire(&pool, refs, shape, 65536, 5));
    pool.enabled = 1;
    CHECK(!r1_texture_retire(&pool, refs, shape, UINT64_MAX, 5));
    CHECK(!r1_texture_retire(&pool, refs, shape, 65536, UINT32_MAX));
    CHECK(r1_texture_retire(&pool, refs, shape, 65536, 5));
    CHECK(!r1_texture_take(&pool, shape, 4));
    CHECK(!r1_texture_take(&pool, shape, 5));
    for (size_t i = 0; i < sizeof incompatible / sizeof incompatible[0]; ++i)
        CHECK(!r1_texture_take(&pool, incompatible[i], 6));
    CHECK(r1_texture_take(&pool, shape, 6) == refs);
    CHECK(!r1_texture_take(&pool, shape, 6));
    CHECK(r1_texture_retire(&pool, refs, shape, R1_TEXTURE_BYTES, 8));
    CHECK(!r1_texture_retire(&pool, refs + 1, shape, 65536, 8));
    pool.enabled = 0;
    CHECK(!r1_texture_take(&pool, shape, 9));
    r1_texture_collect(&pool, 8, release);
    CHECK(!refs[0]);
    r1_texture_collect(&pool, 9, release);
    CHECK(refs[0] == 1 && !pool.bytes);

    pool.enabled = 1;
    for (unsigned i = 1; i <= R1_TEXTURE_CAPACITY; ++i)
        CHECK(r1_texture_retire(&pool, refs + i, shape, 65536, 10 + i));
    CHECK(!r1_texture_retire(&pool, refs, shape, 65536, 100));
    r1_texture_collect(&pool, 11 + R1_TEXTURE_AGE, release);
    CHECK(refs[1] == 1 && !refs[2]);
    r1_texture_drain_idle(&pool, release);
    CHECK(!pool.count && !pool.bytes);
    for (unsigned i = 0; i <= R1_TEXTURE_CAPACITY; ++i)
        CHECK(refs[i] == 1);
    return 0;
}
