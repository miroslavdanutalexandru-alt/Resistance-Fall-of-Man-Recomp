#ifndef R1_TEXTURE_CONTENT_H
#define R1_TEXTURE_CONTENT_H

#include <stdint.h>
#include <string.h>

enum { R1_CONTENT_SLOTS = 32, R1_CONTENT_BYTES = 65536 };

typedef struct {
    uint32_t width, height, fmt, dxgi, pitch, mips, bytes;
} r1_content_key;

typedef struct {
    r1_content_key key;
    int slot;
    unsigned char bytes[R1_CONTENT_BYTES];
} r1_content_entry;

/* Borrow only slots pinned by the current prepass. No GPU references are
 * owned here; discard all entries before resetting the slot used bits. */
typedef struct {
    unsigned count;
    r1_content_entry entries[R1_CONTENT_SLOTS];
} r1_content_batch;

static inline int r1_content_eligible(r1_content_key k, int cube, uint32_t row)
{
    const uint32_t base = k.fmt & 0x9fu;
    if (cube || k.mips != 1 || (base != 0x86 && base != 0x87) ||
        !k.width || !k.height || ((k.width | k.height) & 3) ||
        !k.bytes || k.bytes > R1_CONTENT_BYTES || (k.pitch && k.pitch != row)) return 0;
    return (uint64_t)(k.width / 4) * (base == 0x86 ? 8u : 16u) == row &&
           (uint64_t)row * (k.height / 4) == k.bytes;
}

static inline int r1_content_find(const r1_content_batch* b, r1_content_key k, const void* src)
{
    if (!k.bytes || k.bytes > R1_CONTENT_BYTES) return -1;
    for (unsigned i = 0; i < b->count; ++i) {
        const r1_content_entry* e = &b->entries[i];
        if (e->key.width == k.width && e->key.height == k.height &&
            e->key.fmt == k.fmt && e->key.dxgi == k.dxgi && e->key.pitch == k.pitch &&
            e->key.mips == k.mips && e->key.bytes == k.bytes &&
            !memcmp(e->bytes, src, k.bytes)) return e->slot;
    }
    return -1;
}

/* Single producer. The decoder must read these bytes, not guest memory.
 * Increment count only after the upload, barriers and SRV are recorded. */
static inline r1_content_entry* r1_content_stage(r1_content_batch* b, r1_content_key k,
                                                 const void* src, int slot)
{
    if (b->count >= R1_CONTENT_SLOTS || !k.bytes || k.bytes > R1_CONTENT_BYTES) return NULL;
    r1_content_entry* e = &b->entries[b->count];
    e->key = k;
    e->slot = slot;
    memcpy(e->bytes, src, k.bytes);
    return e;
}
#endif
