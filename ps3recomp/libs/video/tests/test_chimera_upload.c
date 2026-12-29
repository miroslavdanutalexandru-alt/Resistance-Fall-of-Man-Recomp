#include "../r1_chimera_upload.h"
#include <stdio.h>

enum { page = 4096, tail = 17, length = 2 * page + tail };
static unsigned char src[length + 1], mapped[length + 1];
static unsigned char shadow[length + 1], reference[length + 1];
static size_t valid;

static int check(const char* label, size_t bytes, size_t expected, int use_shadow)
{
    memcpy(reference, src, bytes);
    size_t written = r1_chimera_upload(mapped, use_shadow ? shadow : NULL,
                                       valid, src, bytes);
    valid = use_shadow ? bytes : 0;
    int bad_map = memcmp(mapped, reference, sizeof mapped) != 0;
    int bad_shadow = use_shadow && memcmp(shadow, reference, sizeof shadow) != 0;
    if (written != expected || bad_map || bad_shadow) {
        fprintf(stderr, "%s: wrote %zu, expected %zu; mapped mismatch=%d, shadow mismatch=%d\n",
                label, written, expected, bad_map, bad_shadow);
        return 1;
    }
    return 0;
}

int main(void)
{
    memset(src, 0x5a, sizeof src);
    if (check("A", length, length, 1) || check("unchanged", length, 0, 1))
        return 1;
    src[page] ^= 1;
    if (check("B", length, page, 1))
        return 1;
    src[page] ^= 1;
    if (check("A again", length, page, 1))
        return 1;
    src[length - 1] ^= 1;
    if (check("tail", length, tail, 1) ||
        check("shrink", page + 1, 0, 1) ||
        check("regrow", length, page + tail, 1) ||
        check("empty", 0, 0, 1) ||
        check("repopulate", length, length, 1))
        return 1;
    mapped[page] ^= 1; /* A sparse shader write invalidates the full-bank shadow. */
    valid = 0;
    if (check("after sparse write", length, length, 1))
        return 1;
    src[0] ^= 1;
    return check("no shadow", length, length, 0) ||
           check("no shadow unchanged", length, length, 0);
}
