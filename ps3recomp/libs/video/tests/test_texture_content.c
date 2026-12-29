#include "r1_texture_content.h"
#include "rsx_texture_layout.h"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static r1_content_batch batch;

int main(void)
{
    unsigned char a[256], b[256], reference[1024], actual[1024];
    for (unsigned i = 0; i < sizeof a; i++) a[i] = (unsigned char)i;
    for (unsigned fmt = 0x86; fmt <= 0x87; fmt++) {
        rsx_tex_layout tl;
        rsx_texture_layout_pitched(fmt, 16, 16, 0, &tl);
        r1_content_key k = {16, 16, fmt, tl.fmt, 0, 1, tl.row_bytes * tl.rows};
        CHECK(r1_content_eligible(k, 0, tl.row_bytes));
        CHECK(!r1_content_eligible(k, 1, tl.row_bytes));
        CHECK(!r1_content_eligible(k, 0, tl.row_bytes + 1));
        batch.count = 0;
        memcpy(b, a, sizeof a);
        r1_content_entry* staged = r1_content_stage(&batch, k, a, 17);
        CHECK(staged && r1_content_find(&batch, k, b) == -1);
        a[k.bytes - 1] ^= 1;
        memset(reference, 0xa5, sizeof reference);
        memset(actual, 0xa5, sizeof actual);
        rsx_texture_decode(reference, 256, b, 16, 16, &tl, 0);
        rsx_texture_decode(actual, 256, staged->bytes, 16, 16, &tl, 0);
        CHECK(!memcmp(actual, reference, sizeof actual));
        batch.count++;
        CHECK(r1_content_find(&batch, k, b) == 17);
        CHECK(r1_content_find(&batch, k, a) == -1);
        a[k.bytes - 1] ^= 1;
        CHECK(r1_content_find(&batch, k, a) == 17);
        r1_content_key other = k;
        other.mips = 2;
        CHECK(!r1_content_eligible(other, 0, tl.row_bytes) && r1_content_find(&batch, other, b) == -1);
        other = k; other.pitch = tl.row_bytes + 16;
        CHECK(!r1_content_eligible(other, 0, tl.row_bytes) && r1_content_find(&batch, other, b) == -1);
        other = k; other.fmt ^= 0x20;
        CHECK(r1_content_find(&batch, other, b) == -1);
        other = k; other.dxgi++;
        CHECK(r1_content_find(&batch, other, b) == -1);
        other = k; other.width *= 2; other.height /= 2;
        CHECK(r1_content_find(&batch, other, b) == -1);
        batch.count = R1_CONTENT_SLOTS;
        CHECK(!r1_content_stage(&batch, k, b, 1));
        batch.count = 0;
        CHECK(r1_content_find(&batch, k, b) == -1);
    }
    return 0;
}
