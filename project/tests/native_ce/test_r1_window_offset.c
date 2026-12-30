/* C21: SET_WINDOW_OFFSET (OLD RSX_WINDOW_OFFSET). Runs CE's own hooked
 * eng_scissor_rect / eng_clear_rect (cut from the generated engine) and
 * r1_wo_viewport against OLD's rsx_ext_state.h rules (copied below).
 * argv[1] = 1 (on) or 0 (RSX_WINDOW_OFFSET=0: OLD with the offset ignored),
 * argv[2] = generated rsx_draw_engine.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_dispatch.h"
#include "r1_window_offset.h"

rsx_dispatch* r1_wo_rsx(void);
void r1_wo_scissor(u32 w, u32 h, u32 out[4]);
int r1_wo_clear(const rsx_dsp_surface* sf, u32 w, u32 h, u32 out[4]);

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails < 20) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); } fails++; } } while (0)

/* ---- OLD rsx_ext_state.h (ResistancePort ps3recomp/libs/video), verbatim ---- */
static int old_window_viewport(uint32_t vx, uint32_t vy, uint32_t vw, uint32_t vh,
                               uint32_t wo, float tw, float th, float out_xy[2])
{
    const uint32_t x = vx + (wo & 0xFFFFu), y = vy + (wo >> 16);
    if (vw < 2u || vh < 2u || (float)(x + vw) > tw + 0.5f || (float)(y + vh) > th + 0.5f) return 0;
    out_xy[0] = (float)x; out_xy[1] = (float)y;
    return 1;
}
static int old_scissor_clip(float r[4], uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh)
{
    if (!sw || !sh || (sx == 0u && sy == 0u && sw >= 4096u && sh >= 4096u)) return 0;
    const float x0 = (float)sx, y0 = (float)sy, x1 = (float)(sx + sw), y1 = (float)(sy + sh);
    if (r[0] < x0) r[0] = x0;
    if (r[1] < y0) r[1] = y0;
    if (r[2] > x1) r[2] = x1;
    if (r[3] > y1) r[3] = y1;
    if (r[2] < r[0]) r[2] = r[0];
    if (r[3] < r[1]) r[3] = r[1];
    return 1;
}
static int old_clear_rect(uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh, uint32_t wo,
                          float tw, float th, float r[4])
{
    r[0] = 0.0f; r[1] = 0.0f; r[2] = tw; r[3] = th;
    if (!sw || !sh) return 0;
    const uint32_t wx = wo & 0xFFFFu, wy = wo >> 16;
    if (!wx && !wy && sx == 0u && sy == 0u && sw >= 4096u && sh >= 4096u) return 0;
    if (!old_scissor_clip(r, sx + wx, sy + wy, sw, sh)) return 0;
    if (r[2] <= r[0] || r[3] <= r[1]) return -1;
    if (r[0] <= 0.0f && r[1] <= 0.0f && r[2] >= tw && r[3] >= th) return 0;
    return 1;
}
/* ---------------------------------------------------------------------------- */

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

static int count(const char* hay, const char* needle)
{
    int n = 0;
    for (const char* p = hay; p && (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: 1|0 generated_draw_engine.c\n"); return 2; }
    const int on = atoi(argv[1]);
    if (r1_wo_on() != on) { fprintf(stderr, "FAIL mode: r1_wo_on()=%d, expected %d\n", r1_wo_on(), on); return 1; }

    static const u32 targets[][2] = { { 1280u, 720u }, { 640u, 360u }, { 1024u, 512u } };
    static const u32 wos[] = { 0u, 1u, 7u, 320u, 360u, 640u, 1279u, 2000u };
    static const u32 sxs[] = { 0u, 3u, 320u, 640u, 1300u };
    static const u32 sws[] = { 0u, 1u, 100u, 360u, 640u, 1280u, 4096u };
    rsx_dispatch* rsx = r1_wo_rsx();
    long cases = 0, moved = 0;

    for (u32 t = 0; t < 3; t++) {
        const u32 tw = targets[t][0], th = targets[t][1];
        for (u32 a = 0; a < 8; a++) for (u32 b = 0; b < 8; b++) {
            const u32 wo = wos[a] | (wos[b] << 16);
            const u32 wo_old = on ? wo : 0u;
            for (u32 i = 0; i < 5; i++) for (u32 j = 0; j < 7; j++)
            for (u32 k = 0; k < 5; k++) for (u32 l = 0; l < 7; l++) {
                const u32 sx = sxs[i], sw = sws[j], sy = sxs[k], sh = sws[l];
                /* A register never written: CE's no-scissor (seen 0). Written
                 * zero sizes are CE's empty scissor, a separate CE rule. */
                const int unset = !sw && !sh;
                if (!unset && (!sw || !sh)) continue;
                memset(rsx->regs, 0, sizeof rsx->regs);
                memset(rsx->seen, 0, sizeof rsx->seen);
                rsx->regs[0x08C0u >> 2] = sx | (sw << 16);
                rsx->regs[0x08C4u >> 2] = sy | (sh << 16);
                rsx->seen[0x08C0u >> 2] = rsx->seen[0x08C4u >> 2] = unset ? 0u : 1u;
                rsx->regs[R1_M_WINDOW_OFFSET >> 2] = wo;
                cases++;

                /* Draw scissor: OLD clips the (full-target) viewport rect. */
                u32 ce[4];
                r1_wo_scissor(tw, th, ce);
                float r[4] = { 0.0f, 0.0f, (float)tw, (float)th };
                old_scissor_clip(r, sx + (wo_old & 0xFFFFu), sy + (wo_old >> 16), sw, sh);
                const u32 ow = (u32)(r[2] - r[0]), oh = (u32)(r[3] - r[1]);
                if (ow && oh)
                    CHECK(ce[0] == (u32)r[0] && ce[1] == (u32)r[1] && ce[2] == ow && ce[3] == oh,
                          "scissor t%u wo %08X sc %u,%u %ux%u: CE %u,%u %ux%u OLD %g,%g %ux%u",
                          t, wo, sx, sy, sw, sh, ce[0], ce[1], ce[2], ce[3], r[0], r[1], ow, oh);
                else
                    CHECK(!ce[2] || !ce[3], "scissor t%u wo %08X sc %u,%u %ux%u: CE %ux%u, OLD empty",
                          t, wo, sx, sy, sw, sh, ce[2], ce[3]);

                /* Clear rectangle. CE 1 whole / 2 part / 0 none; OLD 0 / 1 / -1. */
                rsx_dsp_surface sf;
                memset(&sf, 0, sizeof sf);
                u32 cr[4];
                const int ck = r1_wo_clear(&sf, tw, th, cr);
                float orc[4];
                const int ok = old_clear_rect(sx, sy, sw, sh, wo_old, (float)tw, (float)th, orc);
                const int ok_ce = ok == 0 ? 1 : ok == 1 ? 2 : 0;
                CHECK(ck == ok_ce, "clear t%u wo %08X sc %u,%u %ux%u: CE %d OLD %d", t, wo, sx, sy, sw, sh, ck, ok);
                if (ck == 2 && ok == 1)
                    CHECK(cr[0] == (u32)orc[0] && cr[1] == (u32)orc[1] &&
                          cr[2] == (u32)(orc[2] - orc[0]) && cr[3] == (u32)(orc[3] - orc[1]),
                          "clear rect t%u wo %08X sc %u,%u %ux%u", t, wo, sx, sy, sw, sh);
            }

            /* Viewport: CE moves VIEWPORT_TRANSLATE by what OLD moved the
             * D3D viewport origin. */
            static const u32 vxs[] = { 0u, 10u, 320u, 640u };
            static const u32 vws[] = { 0u, 1u, 2u, 320u, 640u, 1280u };
            for (u32 i = 0; i < 4; i++) for (u32 j = 0; j < 6; j++)
            for (u32 k = 0; k < 4; k++) for (u32 l = 0; l < 6; l++) {
                const u32 vx = vxs[i], vw = vws[j], vy = vxs[k], vh = vws[l];
                float tr[2] = { 100.25f, 50.5f };
                r1_wo_viewport(wo, vx, vy, vw, vh, tw, th, tr);
                float oxy[2];
                float dx = 0.0f, dy = 0.0f;
                if (old_window_viewport(vx, vy, vw, vh, wo_old, (float)tw, (float)th, oxy)) {
                    dx = oxy[0] - (float)vx; dy = oxy[1] - (float)vy;
                }
                if (dx != 0.0f || dy != 0.0f) moved++;
                CHECK(tr[0] == 100.25f + dx && tr[1] == 50.5f + dy,
                      "viewport t%u wo %08X vp %u,%u %ux%u: CE +%g,+%g OLD +%g,+%g",
                      t, wo, vx, vy, vw, vh, tr[0] - 100.25f, tr[1] - 50.5f, dx, dy);
                cases++;
            }
        }
    }
    CHECK(on ? moved > 1000 : moved == 0, "viewport moves: %ld", moved);

    /* Pins: the hooks in the shipped engine. */
    char* de = slurp(argv[2]);
    CHECK(de != NULL, "cannot read %s", argv[2]);
    CHECK(count(de, "rsx_dsp_reg(&g.rsx, R1_M_WINDOW_OFFSET)") == 3, "window offset reads != 3");
    CHECK(count(de, "r1_wo_viewport(rsx_dsp_reg(&g.rsx, R1_M_WINDOW_OFFSET), vp.x, vp.y, vp.w, vp.h,") == 1,
          "viewport hook missing");
    {
        const char* get = de ? strstr(de, "    rsx_dsp_get_viewport(&g.rsx, &vp);\n    if (vp.scale[0] != 0.0f || vp.translate[0] != 0.0f)\n        r1_wo_viewport(") : NULL;
        const char* use = de ? strstr(de, "xf[4] = (vp.translate[0] - W * 0.5f) / (W * 0.5f);") : NULL;
        CHECK(get && use && get < use, "viewport moved before the transform epilogue reads it");
    }
    free(de);

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("c21 window offset (%s): CE == OLD RSX_WINDOW_OFFSET on %ld cases (%ld viewport moves)\n",
           on ? "on" : "off", cases, moved);
    return 0;
}
