#include "../r1_draw_textures.h"

typedef struct {
    R1DrawTexture tex[16];
    int rt[16], slot, vs;
} Snapshot;

int main(void)
{
    R1DrawTexture current[16];
    Snapshot expected = {0}, draws[2] = {0};
    expected.slot = -1;
    expected.vs = 42;
    for (unsigned u = 0; u < 16; ++u) {
        R1DrawTexture t = {u + 1, 0x80000000u + u, 512, 256, u, 17, 2048, 9,
                           u == 15, u != 7, 3, 22, 23, 24, 25};
        current[u] = expected.tex[u] = t;
        expected.rt[u] = -1;
    }
    for (int i = 0; i < 2; ++i) {
        draws[i].vs = 42;
        r1_pack_textures(draws[i].tex, draws[i].rt, &draws[i].slot, current, 16);
        if (memcmp(&draws[i], &expected, sizeof expected)) return 1;
    }
    current[15].pitch = 128;
    draws[0].tex[0].raw = 0;
    draws[0].rt[15] = 4;
    draws[0].slot = 3;
    if (memcmp(&draws[1], &expected, sizeof expected) || current[0].raw != 0x80000000u) return 2;

    /* Recycle one retired record while the other is still in flight. */
    r1_pack_textures(draws[0].tex, draws[0].rt, &draws[0].slot, current, 16);
    if (memcmp(&draws[1], &expected, sizeof expected)) return 3;
    expected.tex[15].pitch = 128;
    return memcmp(&draws[0], &expected, sizeof expected) != 0;
}
