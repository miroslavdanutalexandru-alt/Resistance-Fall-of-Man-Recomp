/* V17: OLD RSX_TEX_MIPS (rsx_d3d12_backend.c tex_mips_on / vp_upload_tex_slot_impl). On (default):
 * CE uploads the guest mip chain, every level OLD uploaded at OLD's guest offset; off
 * (RSX_TEX_MIPS=0): 2D textures go up as level 0 alone, cubes and 3D keep their chain.
 * argv[1] = 1 on / 0 off (RSX_TEX_MIPS=0 in the environment), argv[2] = generated draw engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_texture_layout.h"
#include "r1_tex_mips.h"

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

/* OLD tex_mips_on (verbatim parse). */
static int old_parse(const char* e) { return e ? atoi(e) : 1; }

/* OLD vp_upload_tex_slot_impl: levels uploaded (nm) and tex_src_nb's guest offset of each. */
static unsigned old_levels(int en, unsigned w, unsigned h, unsigned mips, int cube,
                           const rsx_tex_layout* tl, unsigned long long goff[16])
{
    const int dxt = tl->compressed;
    const unsigned bpp = dxt ? 1u : tl->bytes_per_texel;
    unsigned nm = 1, lw = w, lh = h;
    goff[0] = 0;
    if (en && !cube && mips > 1 && (dxt || tl->swizzled)) {
        unsigned long long o = 0;
        for (unsigned L = 1; L < mips && L < 16; L++) {
            const unsigned nw = lw > 1 ? lw >> 1 : 1, nh = lh > 1 ? lh >> 1 : 1;
            if (dxt && (nw < 4 || nh < 4 || (nw & 3) || (nh & 3))) break;
            o += dxt ? (unsigned long long)((lw + 3) / 4) * ((lh + 3) / 4) * (tl->block_bytes ? tl->block_bytes : 16u)
                     : (unsigned long long)lw * lh * bpp;
            goff[L] = o;
            lw = nw; lh = nh;
            nm = L + 1;
        }
    }
    /* OLD sets td.MipLevels = nm unclamped; D3D12 rejects more levels than the full chain
     * (CreateCommittedResource E_INVALIDARG), so a longer ask never had a texture to match. */
    unsigned full = 1;
    for (unsigned m = w > h ? w : h; m > 1; m >>= 1) full++;
    return nm < full ? nm : full;
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: 1|0 rsx_draw_engine.c\n"); return 2; }
    const int expect_on = atoi(argv[1]);

    /* 1. Parse = OLD, and the switch this process sees. */
    static const char* vals[] = { "0", "1", "2", "-1", "00", "0x1", "abc", "", " 1", "1junk" };
    CHECK(r1_tex_mips_parse(NULL) == old_parse(NULL), "unset");
    for (unsigned i = 0; i < sizeof vals / sizeof vals[0]; i++)
        CHECK(r1_tex_mips_parse(vals[i]) == old_parse(vals[i]), "parse '%s'", vals[i]);
    CHECK((r1_tex_mips_on() != 0) == (expect_on != 0), "RSX_TEX_MIPS on=%d, expected %d", r1_tex_mips_on(), expect_on);

    /* 2. r1_tex_levels: identity when on; off cuts 2D only. */
    static const unsigned lvls[] = { 0, 1, 2, 9, 14 };
    for (int cube = 0; cube < 2; cube++)
        for (unsigned depth = 0; depth < 3; depth++)
            for (unsigned i = 0; i < sizeof lvls / sizeof lvls[0]; i++) {
                const unsigned want = !expect_on && !cube && depth <= 1 && lvls[i] > 1 ? 1u : lvls[i];
                CHECK(r1_tex_levels(lvls[i], cube, depth) == want, "levels %u cube %d depth %u", lvls[i], cube, depth);
            }

    /* 3. 2D textures: CE's uploaded chain vs OLD's (DXT1/3/5, swizzled and linear ARGB8/B8). */
    static const unsigned fmts[] = { 0x86, 0x87, 0x88, 0xA6, 0x85, 0x81, 0xA5 };
    static const unsigned dims[][2] = { {256, 256}, {512, 128}, {64, 64}, {16, 16}, {8, 32}, {1, 1}, {128, 4} };
    int compared = 0;
    for (unsigned f = 0; f < sizeof fmts / sizeof fmts[0]; f++)
        for (unsigned d = 0; d < sizeof dims / sizeof dims[0]; d++)
            for (unsigned m = 1; m <= 10; m++) {
                const unsigned w = dims[d][0], h = dims[d][1];
                rsx_tex_level lv[RSX_MAX_TEXTURE_LEVELS];
                const unsigned n = rsx_texture_mip_chain(fmts[f], w, h, r1_tex_levels(m, 0, 1), 0, lv);
                unsigned long long goff[16];
                const unsigned on = old_levels(expect_on, w, h, m, 0, &lv[0].tl, goff);
                if (!expect_on) { CHECK(n == 1 && on == 1, "off: fmt %02X %ux%u m%u CE %u OLD %u", fmts[f], w, h, m, n, on); continue; }
                CHECK(n >= on, "on: fmt %02X %ux%u m%u CE %u < OLD %u levels", fmts[f], w, h, m, n, on);
                for (unsigned L = 1; L < on && L < n; L++) {
                    compared++;
                    CHECK(lv[L].offset == goff[L], "fmt %02X %ux%u level %u CE off %u OLD %llu",
                          fmts[f], w, h, L, lv[L].offset, goff[L]);
                }
            }
    if (expect_on) CHECK(compared > 100, "too few OLD levels compared (%d)", compared);

    /* 4. Pins: the cut sits in eng_texture_slot before the span (hash range), the stand-in ask and every upload. */
    char* de = slurp(argv[2]);
    CHECK(de != NULL, "cannot read %s", argv[2]);
    if (de) {
        const char* slot = strstr(de, "#include \"");
        const char* fn = strstr(de, "\nstatic u32 eng_texture_slot(u32 location, u32 offset, u32 fmt, u32 w, u32 h,");
        const char* hook = strstr(de, "    if (!depth) depth = 1;\n    levels = r1_tex_levels(levels, cube, depth);");
        const char* gf = hook ? strstr(hook, "    const u32 gfmt = fmt & ~ENG_TEX_SIGNED;") : NULL;
        const char* span = hook ? strstr(hook, "eng_texture_slot_span(gfmt, w, h, levels, pitch, cube, depth);") : NULL;
        const char* end = hook ? strstr(hook, "\n}\n") : NULL;
        CHECK(slot && strstr(de, "r1_tex_mips.h\"\nstatic u32 eng_texture_slot(") != NULL, "include missing");
        CHECK(fn && hook && hook > fn && gf && span && end && gf < span && span < end, "hook missing or misplaced");
        int ups = 0;
        for (const char* p = de; (p = strstr(p, "eng_texture_upload(")) != NULL; p++) {
            if (p > de + 11 && !strncmp(p - 11, "static u32 ", 11)) continue;
            ups++;
            CHECK(hook && p > hook && p < end, "eng_texture_upload call outside the cut");
        }
        CHECK(ups == 3, "expected 3 upload calls, saw %d", ups);
        free(de);
    }

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("v17 tex mips (%s): CE chain == OLD RSX_TEX_MIPS (%d levels compared)\n", expect_on ? "on" : "off", compared);
    return 0;
}
