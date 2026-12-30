/* Y17: soft particles / fog read the scene zeta as A8R8G8B8 (OLD R1
 * RSX_ZETA_AS_COLOR, rsx_d3d12_backend.c zc_find/zc_mapping). CE already does
 * this through its packed depth copy (rsx_draw_engine.c eng_zdepth_packed +
 * the Vulkan depth-pack helper); this test proves the presented bytes, the
 * R1 extent and the draw-order invalidation equal OLD's.
 * argv[1] = CE draw engine, argv[2] = rsx_vulkan_encode.inc, argv[3] = Vulkan engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_texture_layout.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)

static char* slurp(const char* p)
{
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) {
        size_t k = 0;
        for (long i = 0; i < n; i++) if (b[i] != '\r') b[k++] = b[i];
        b[k] = 0;
    }
    fclose(f);
    return b;
}

/* kHelperPackPS (pinned): resource R,G,B,A = d15..8, d7..0, 0, d23..16. */
static unsigned ce_pack(float depth, unsigned char res[4])
{
    float s = depth < 0.0f ? 0.0f : depth > 1.0f ? 1.0f : depth;
    volatile float scaled = s * 16777215.0f;
    unsigned v = (unsigned)scaled;
    if (scaled - (float)v >= 0.5f) v++;
    res[0] = (unsigned char)((v >> 8) & 255u);
    res[1] = (unsigned char)(v & 255u);
    res[2] = 0;
    res[3] = (unsigned char)((v >> 16) & 255u);
    return v;
}

/* CE: eng_mapping(remap, 0x85) over the packed resource; out = A,R,G,B. */
static void ce_present(unsigned ctrl1, const unsigned char res[4], unsigned char out[4])
{
    unsigned char sel[4];
    rsx_texture_component_remap(ctrl1, 0x85u, sel);
    for (int i = 0; i < 4; i++)
        out[i] = sel[i] == RSX_REMAP_ONE ? 255 : sel[i] == RSX_REMAP_ZERO ? 0 : res[sel[i]];
}

/* OLD: guest A,R,G,B = d23..16, d15..8, d7..0, stencil read as 1 (zc_mapping
 * M[] = {1,0,5,2}), then the unit's crossbar. */
static void old_present(unsigned ctrl1, unsigned d, unsigned char out[4], int* reads_b)
{
    const unsigned char guest[4] = { (unsigned char)(d >> 16), (unsigned char)(d >> 8), (unsigned char)d, 255 };
    if (!(ctrl1 & 0xFFFFu)) ctrl1 = 0xAAE4u;
    *reads_b = 0;
    for (int i = 0; i < 4; i++) {
        unsigned s = (ctrl1 >> (i * 2)) & 3u, op = (ctrl1 >> (8 + i * 2)) & 3u;
        if (op >= 2 && s == 3) *reads_b = 1;
        out[i] = op == 0 ? 0 : op == 1 ? 255 : guest[s];
    }
}

/* CE eng_packed_extent + the aa_pitch rule of the depth-writing draw (pinned). */
static int ce_extent(unsigned surf_fmt, unsigned zeta_pitch, unsigned clip_w, unsigned gw, unsigned gh,
                     unsigned tw, unsigned th, unsigned tpitch, unsigned tfmt)
{
    const unsigned aa = (surf_fmt >> 12) & 15u, depth_format = (surf_fmt >> 5) & 7u, raster = (surf_fmt >> 8) & 15u;
    const unsigned aa_pitch = (aa == 3u || aa == 4u || aa == 5u) && depth_format == 2u && raster == 1u &&
                              clip_w && clip_w <= zeta_pitch / 8u ? zeta_pitch : 0;
    if (tw == gw && th == gh) return 1;
    const unsigned rows = aa == 3u ? 1u : 2u;
    return aa_pitch && tpitch == aa_pitch && (tfmt & 0x20u) && tw == 2u * gw && th == rows * gh;
}

/* OLD zc_find: same address, each axis 1x or 2x the zeta. */
static int old_extent(unsigned gw, unsigned gh, unsigned tw, unsigned th)
{
    return (tw == gw || tw == 2u * gw) && (th == gh || th == 2u * gh);
}

static int has(const char* hay, const char* needle, const char* what)
{
    const int ok = hay && strstr(hay, needle) != NULL;
    CHECK(ok, "pin missing (%s): %s", what, needle);
    return ok;
}

static int count(const char* hay, const char* needle)
{
    int n = 0;
    for (const char* p = hay; p && (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

int main(int argc, char** argv)
{
    if (argc < 4) { fprintf(stderr, "usage: draw_engine encode.inc vulkan_engine\n"); return 2; }

    /* 1. Every D24 value packs back to itself. */
    for (unsigned d = 0; d <= 0xFFFFFFu; d++) {
        unsigned char res[4];
        const unsigned v = ce_pack((float)d / 16777215.0f, res);
        if (v != d) { CHECK(0, "pack round trip d=0x%06X -> 0x%06X", d, v); break; }
    }

    /* 2. Presented bytes equal OLD for every crossbar that does not source
     *    the stencil lane; R1's fog/soft particles use 0x6AE4 (B op = ONE). */
    static const unsigned depths[] = { 0x000000u, 0x000001u, 0x0000FFu, 0x00FF00u, 0x123456u,
                                       0x7F80FFu, 0xABCDEFu, 0xFF0000u, 0xFFFFFEu, 0xFFFFFFu };
    int r1_reads_b = 1, compared = 0;
    for (unsigned c = 0; c < 0x10000u; c++) {
        for (unsigned k = 0; k < sizeof depths / sizeof depths[0]; k++) {
            unsigned char res[4], ce[4], old[4]; int rb;
            ce_pack((float)depths[k] / 16777215.0f, res);
            ce_present(c, res, ce);
            old_present(c, depths[k], old, &rb);
            if (c == 0x6AE4u) r1_reads_b = rb;
            if (rb) continue;
            compared++;
            if (memcmp(ce, old, 4)) {
                CHECK(0, "remap 0x%04X d=0x%06X CE %02X%02X%02X%02X OLD %02X%02X%02X%02X", c, depths[k],
                      ce[0], ce[1], ce[2], ce[3], old[0], old[1], old[2], old[3]);
                c = 0x10000u; break;
            }
        }
    }
    CHECK(!r1_reads_b, "R1 remap 0x6AE4 must not source the stencil lane");
    CHECK(compared > 100000, "too few remaps compared (%d)", compared);

    /* 3. R1 extent: zeta 0xEC0000 1280x720, surface 0x090A3148 (A8R8G8B8,
     *    Z24S8, linear, AA 3), zeta pitch 0x2800; fps 0x01675CC1/0x01676001/
     *    0x01676801 read it as 0xE5 2560x720 (pitch 2560*4). */
    CHECK(ce_extent(0x090A3148u, 0x2800u, 1280u, 1280u, 720u, 2560u, 720u, 2560u * 4u, 0xE5u),
          "CE rejects R1's 2560x720 zeta read");
    CHECK(old_extent(1280u, 720u, 2560u, 720u), "OLD model rejects R1's read");
    CHECK(ce_extent(0x090A3148u, 0x2800u, 1280u, 1280u, 720u, 1280u, 720u, 0u, 0x85u), "CE exact size");

    /* 4. Pins: CE code the models above mirror. */
    char* de = slurp(argv[1]);
    char* enc = slurp(argv[2]);
    char* ve = slurp(argv[3]);
    CHECK(de && enc && ve, "cannot read sources");
    has(enc, "precise float scaled = saturate(dsrc.Load(int3(i.pos.xy, 0))) * 16777215.0;", "pack scale");
    has(enc, "uint v = uint(scaled) + (frac(scaled) >= 0.5 ? 1u : 0u);", "pack round");
    has(enc, "return float4(float((v >> 8) & 255u), float(v & 255u), 0.0, float((v >> 16) & 255u)) / 255.0;", "pack layout");
    has(ve, "VkComponentMapping m = { swz(sel[1]), swz(sel[2]), swz(sel[3]), swz(sel[0]) };", "eng_mapping");
    has(ve, "v->sample_alpha=eng_mapping(remap,rsx_format).a;", "surface_view remap");
    has(de, "if (t->width == z->guest_w && t->height == z->guest_h) return 1;", "extent exact");
    has(de, "const u32 rows = z->aa_mode == 3u ? 1u : 2u;", "extent rows");
    has(de, "t->width == 2u * z->guest_w && t->height == rows * z->guest_h;", "extent 2x");
    has(de, "(aa_mode == 3u || aa_mode == 4u || aa_mode == 5u) &&", "aa_pitch modes");
    has(de, "sf.depth_format == 2u && sf.raster_type == 1u && !sf.clip_x && !sf.clip_y &&", "aa_pitch surface");
    has(de, "sf.clip_w && sf.clip_h && sf.clip_w <= sf.zeta_pitch / 8u ? sf.zeta_pitch : 0;", "aa_pitch pitch");
    has(de, "if (base_fmt == 0x85u && maybe && !t.cubemap) {", "0x85 read path");
    has(de, "const u32 pk = eng_zdepth_packed(i);", "packed bind");
    has(de, "? g.be->surface_view(g.be->user, pk, t.remap & 0xFFFFu, t.format) : 0;", "packed view remap");
    has(de, "if (best == ENG_INVALID || z->written > g.zdepths[best].written) best = i;", "latest zeta");
    has(de, "if (z->packed_valid && z->packed && z->packed_w == cw && z->packed_h == ch) return z->packed;", "packed cache");
    /* Draw order: a depth-writing draw and a depth clear both drop the copy. */
    CHECK(count(de, "g.zdepths[zslot].packed_valid = 0;") >= 2, "packed copy not invalidated by draw+clear");
    has(de, "if (zslot != ENG_INVALID && rs->depth_test && rs->depth_write && rs->depth_func != 0x0200u) {", "depth write");
    /* Y3 order: a colour target at the address wins, then the newest packed
     * zeta (OLD off_rt_find before zc_find). */
    {
        const char* rt = de ? strstr(de, "        if (sampled >= 0) {\n            const eng_surface* src = &g.surfaces[sampled];") : NULL;
        const char* zc = de ? strstr(de, "if (base_fmt == 0x85u && maybe && !t.cubemap) {") : NULL;
        CHECK(rt && zc && rt < zc, "colour target must be chosen before the packed zeta");
    }
    free(de); free(enc); free(ve);

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("y17 zeta-as-colour: CE packed depth == OLD RSX_ZETA_AS_COLOR (%d remap cases)\n", compared);
    return 0;
}
