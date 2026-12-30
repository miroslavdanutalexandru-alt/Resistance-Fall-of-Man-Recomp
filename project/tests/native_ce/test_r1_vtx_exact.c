/* C27: the generated rsx_vertex_compact.c normalises S1 and CMP as OLD's RSX_VTX_EXACT did
 * (S1 (x + 0.5) / 32767.5, CMP 11/11/10-bit fields as 16-bit fixed point / 32767), bit for bit on
 * every fetch path (decode via fetch_one, fetch_many's block loops, fetch_all's fast and general
 * loops) for all 65536 S1 values and every CMP field value. argv[1] is the expected mode:
 * 1 = default, 0 = RSX_VTX_EXACT=0 (CE's x / 32767, x / 1023, x / 511). */
#include "rsx_vertex_compact.h"
#include "rsx_vertex_formats.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t g_rsx_engine_frame;
extern volatile int g_rsx_vfetch_fast;

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; if (fails <= 20) { \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

enum { NV = 16384 };
static uint8_t guest[NV * 4 * 2];
static const u8* guest_ptr(void* user, u32 location, u32 offset, u32 min_bytes)
{
    (void)user; (void)location;
    if ((u64)offset + min_bytes > sizeof guest) return NULL;
    return guest + offset;
}

static float s1_ref(int exact, int s)
{
    return exact ? ((float)s + 0.5f) / 32767.5f : (float)s / 32767.0f;
}

static void cmp_ref(int exact, u32 w, float out[4])
{
    const int x = (int)(w << 21) >> 21, y = (int)(w << 10) >> 21, z = (int)w >> 22;
    if (exact) {
        out[0] = (float)(x * 32) / 32767.0f; out[1] = (float)(y * 32) / 32767.0f;
        out[2] = (float)(z * 64) / 32767.0f;
    } else {
        out[0] = (float)x / 1023.0f; out[1] = (float)y / 1023.0f; out[2] = (float)z / 511.0f;
    }
    out[3] = 1.0f;
}

static float outs[3][NV][4];

/* every path's output for nv vertices of one 4-component (or CMP) attribute in slot 0 */
static void fetch_paths(u32 type, u32 nv)
{
    static rsx_vertex_fetch_plan plan;
    static rsx_vertex_ref refs[NV];
    memset(&plan, 0, sizeof plan);
    rsx_vertex_layout_plan_init(&plan.layout, 1u);
    plan.guest_ptr = guest_ptr;
    rsx_vertex_fetch_attr* f = &plan.attr[0];
    f->desc.type = type;
    f->desc.size = type == RSX_VTX_TYPE_CMP32 ? 1 : 4;
    f->elem_size = rsx_vertex_attrib_size(type, f->desc.size);
    f->desc.stride = f->stride = f->elem_size;
    for (u32 i = 0; i < nv; i++) { refs[i].vertex_id = i; refs[i].base_index = 0; }
    rsx_vertex_fetch_plan_prepare(&plan, refs, nv);
    CHECK(plan.attr[0].stable_base != NULL, "no stable range for type %u", type);
    CHECK(plan.layout.stride == 16, "layout stride %u", plan.layout.stride);
    for (u32 i = 0; i < nv; i++)
        CHECK(rsx_vertex_fetch_one(&plan, &refs[i], (u8*)outs[0][i]), "fetch_one %u", i);
    CHECK(rsx_vertex_fetch_many(&plan, refs, nv, (u8*)outs[1]), "fetch_many");
    CHECK(rsx_vertex_fetch_all(&plan, refs, nv, (u8*)outs[2]), "fetch_all");
}

static int same(float a, float b) { return memcmp(&a, &b, 4) == 0; }

int main(int argc, char** argv)
{
    const int exact = argc > 1 ? atoi(argv[1]) : 1;
    static const char* path[3] = { "fetch_one", "fetch_many", "fetch_all" };
    for (int fast = 1; fast >= 0; fast--) {
        g_rsx_vfetch_fast = fast;
        /* S1: all 65536 values, four per vertex */
        for (u32 v = 0; v < 65536; v++) {
            guest[v * 2] = (uint8_t)(v >> 8);
            guest[v * 2 + 1] = (uint8_t)v;
        }
        fetch_paths(RSX_VTX_TYPE_SNORM16, NV);
        for (int p = 0; p < 3; p++)
            for (u32 v = 0; v < 65536; v++) {
                const float want = s1_ref(exact, (int16_t)(uint16_t)v), got = outs[p][v / 4][v % 4];
                CHECK(same(got, want), "S1 %s fast=%d %d: %.9g != %.9g", path[p], fast,
                      (int16_t)(uint16_t)v, got, want);
            }
        /* CMP: every 11-bit x and y and every 10-bit z, mixed across the words */
        for (u32 i = 0; i < NV; i++) {
            const u32 w = (i & 0x7FFu) | (((i * 7u + 3u) & 0x7FFu) << 11) | (((i * 13u + 5u) & 0x3FFu) << 22);
            guest[i * 4] = (uint8_t)(w >> 24); guest[i * 4 + 1] = (uint8_t)(w >> 16);
            guest[i * 4 + 2] = (uint8_t)(w >> 8); guest[i * 4 + 3] = (uint8_t)w;
        }
        fetch_paths(RSX_VTX_TYPE_CMP32, NV);
        for (int p = 0; p < 3; p++)
            for (u32 i = 0; i < NV; i++) {
                const u32 w = ((u32)guest[i * 4] << 24) | ((u32)guest[i * 4 + 1] << 16) |
                              ((u32)guest[i * 4 + 2] << 8) | guest[i * 4 + 3];
                float want[4];
                cmp_ref(exact, w, want);
                for (int c = 0; c < 4; c++)
                    CHECK(same(outs[p][i][c], want[c]), "CMP %s fast=%d %08X[%d]: %.9g != %.9g",
                          path[p], fast, w, c, outs[p][i][c], want[c]);
            }
    }
    /* the endpoints OLD's comment promises */
    if (exact) {
        CHECK(s1_ref(1, -32768) == -1.0f && s1_ref(1, 32767) == 1.0f, "S1 endpoints");
    }
    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("vtx_exact=%d: S1 x65536 and CMP x%d match on all paths\n", exact, NV);
    return 0;
}
