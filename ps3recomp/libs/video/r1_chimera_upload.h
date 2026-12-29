#ifndef R1_CHIMERA_UPLOAD_H
#define R1_CHIMERA_UPLOAD_H

#include <stddef.h>
#include <string.h>

/* The caller exclusively owns a fenced slot. Its separate CPU shadow mirrors
 * the first valid bytes of the write-only mapping. Set valid = bytes after
 * each shadowed upload, even on shrink; reset it on slot replacement. */
static inline size_t r1_chimera_upload(void* mapped, void* shadow, size_t valid,
                                       const void* src, size_t bytes)
{
    unsigned char* dst = (unsigned char*)mapped;
    unsigned char* previous = (unsigned char*)shadow;
    const unsigned char* current = (const unsigned char*)src;
    size_t written = 0;

    if (!bytes)
        return 0;
    if (!shadow) {
        memcpy(mapped, src, bytes);
        return bytes;
    }

    for (size_t offset = 0; offset < bytes; ) {
        size_t span = bytes - offset;
        if (span > 4096)
            span = 4096;
        if (offset + span > valid ||
            memcmp(previous + offset, current + offset, span) != 0) {
            memcpy(dst + offset, current + offset, span);
            memcpy(previous + offset, current + offset, span);
            written += span;
        }
        offset += span;
    }
    return written;
}

#endif
