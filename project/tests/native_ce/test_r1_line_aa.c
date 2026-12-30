/* C25: OLD RSX_LINE_AA (LINE_SMOOTH_ENABLE -> AntialiasedLineEnable) on CE.
 * argv: mode (1 = default on, 0 = RSX_LINE_AA=0), generated draw engine, Vulkan engine, encode.inc. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r1_line_aa.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; if (fails < 20) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* OLD rsx_d3d12_backend.c: ext_env = atoi(getenv) or the default; rsx_commands.c:609
 * line_smooth = data ? 1 : 0; x |= RSX_X_LINE_AA when line_aa_on() && line_smooth. */
static int old_line_aa_on(void) { const char* e = getenv("RSX_LINE_AA"); return e ? atoi(e) : 1; }
static int old_line_aa(unsigned data) { unsigned line_smooth = data ? 1u : 0u; return old_line_aa_on() && line_smooth; }

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) { printf("FAIL: cannot open %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* s = (char*)malloc((size_t)n + 1);
    s[fread(s, 1, (size_t)n, f)] = 0;
    fclose(f);
    return s;
}

static const char* at(const char* hay, const char* needle, const char* what)
{
    const char* p = strstr(hay, needle);
    CHECK(p != NULL, "missing %s", what);
    return p;
}

static const char* between(const char* src, const char* a, const char* b, const char* what)
{
    const char* pa = strstr(src, a);
    const char* pb = pa ? strstr(pa, b) : NULL;
    CHECK(pa && pb, "missing span %s", what);
    if (!pa || !pb) return NULL;
    size_t n = (size_t)(pb - pa);
    char* s = (char*)malloc(n + 1); memcpy(s, pa, n); s[n] = 0;
    return s;
}

int main(int argc, char** argv)
{
    if (argc < 5) { printf("usage: test_r1_line_aa mode engine vk_engine encode\n"); return 2; }
    const int mode = atoi(argv[1]);
    CHECK(r1_line_aa_on() == mode, "r1_line_aa_on %d, expected %d", r1_line_aa_on(), mode);
    CHECK(!!old_line_aa_on() == mode, "OLD rule disagrees with the test mode");

    static const unsigned regs[] = { 0, 1, 2, 0x100, 0x80000000u, 0xFFFFFFFFu };
    for (unsigned i = 0; i < sizeof regs / sizeof regs[0]; i++) {
        const unsigned bit = r1_line_aa_bit(regs[i]);
        CHECK(bit == (unsigned)old_line_aa(regs[i]), "bit for 0x%08X: %u, OLD %d", regs[i], bit, old_line_aa(regs[i]));
        /* blend_mrt as decoded: bits 1-3 from 0x036C stay what the MRT backends read. */
        for (unsigned m = 0; m < 16; m++) {
            const unsigned mrt = (m & 0xEu) | bit;
            for (unsigned r = 1; r < 4; r++)
                CHECK(((mrt >> r) & 1u) == ((m >> r) & 1u), "MRT %u blend changed (0x036C=%X)", r, m);
            for (int cls = 0; cls < 3; cls++)
                for (int sl = 0; sl < 2; sl++) {
                    const int want = cls == 1 && sl && old_line_aa(regs[i]);
                    CHECK(r1_line_aa_pso(cls, mrt, sl) == want, "pso cls %d smooth %d reg 0x%X", cls, sl, regs[i]);
                }
        }
    }

    /* Hooks in the generated sources. */
    const char* eng = slurp(argv[2]);
    const char* dec = between(eng, "void rsx_draw_engine_decode_render_state(const rsx_dispatch* rsx,",
                              "static const rsx_be_render_state* eng_draw_render_state(", "decode");
    if (dec) {
        const char* a = at(dec, "rs->blend_mrt      = rsx_dsp_reg(rsx, 0x036C) & 0xEu;", "blend_mrt decode");
        const char* b = at(dec, "rs->blend_mrt |= r1_line_aa_bit(rsx_dsp_reg(rsx, R1_M_LINE_SMOOTH));", "line AA bit");
        CHECK(a && b && a < b, "line AA bit must follow the 0x036C decode");
    }
    const char* cache = between(eng, "static const rsx_be_render_state* eng_draw_render_state(",
                                "rsx_draw_engine_decode_render_state(&g.rsx, &last.rs);", "cache");
    if (cache) {
        const char* hit = at(cache, "last.r1_ls == r[R1_M_LINE_SMOOTH >> 2]) {", "cache compare");
        const char* ret = strstr(cache, "return &last.rs;");
        CHECK(hit && ret && hit < ret, "LINE_SMOOTH must be part of the cache hit test");
        at(cache, "last.r1_ls = r[R1_M_LINE_SMOOTH >> 2];", "cache store");
    }
    CHECK(R1_M_LINE_SMOOTH > 0x0380u, "0x03BC lies outside the cached register block");

    const char* vk = slurp(argv[3]);
    const char* pso = between(vk, "static VkPipeline eng_build_pso_ex(", "vkCreateGraphicsPipelines", "pso");
    if (pso) {
        const char* rs = at(pso, "const rsx_be_render_state* rs = &p->rs;", "rs");
        const char* ls = at(pso, "if (r1_line_aa_pso(cls, rs->blend_mrt, s_r1_smooth_lines)) {", "pso line state");
        at(pso, "r1_ls.lineRasterizationMode = VK_LINE_RASTERIZATION_MODE_RECTANGULAR_SMOOTH_EXT;", "smooth mode");
        at(pso, "rz.pNext = &r1_ls;", "rz chain");
        CHECK(rs && ls && rs < ls, "line state before rs");
        CHECK(!strstr(pso, "alphaToCoverageEnable") && !strstr(pso, "sampleShadingEnable"),
              "smooth lines need alpha-to-coverage and sample shading off");
    }
    const char* decl = at(vk, "static int s_r1_smooth_lines;", "smooth flag");
    const char* inc = strstr(vk, "#include \"rsx_vulkan_encode.inc\"");
    CHECK(decl && inc && decl < inc && decl < strstr(vk, "static VkPipeline eng_build_pso_ex("), "flag declared too late");

    const char* enc = slurp(argv[4]);
    const char* dev = between(enc, "const char* dext[6]; u32 ndext = 0;", "VKCHECK(vkCreateDevice(", "device");
    if (dev) {
        const char* q = at(dev, "if (q.smoothLines) { dext[ndext++] = r1x; s_r1_smooth_lines = 1; }", "ext enable");
        const char* off = at(dev, "if (r1x && r1_line_aa_on()) {", "env gate");
        const char* chain = at(dev, "if (s_r1_smooth_lines) { if (e13.pNext) em5.pNext = &r1_elf; else e13.pNext = &r1_elf; }", "feature chain");
        const char* m5 = at(dev, "e13.pNext = (s_has_maint5 && fm5.maintenance5) ? &em5 : NULL;", "e13 chain");
        const char* dci = at(dev, "dci.pNext = &e2;", "dci");
        CHECK(off && q && off < q && m5 && chain && m5 < chain && chain < dci, "device hook order");
        at(dev, "r1_elf.smoothLines = VK_TRUE;", "smoothLines enable");
    }
    CHECK(!strstr(enc, "const char* dext[4];"), "dext too small for a third extension");

    printf("%s (mode %d)\n", fails ? "FAILED" : "ok", mode);
    return fails ? 1 : 0;
}
