#include <cmath>
#define RFOM_FC_FWD 1.0   /* the camera's +axis row is forward */
/* RFOM_FREECAM (opt-in, photo mode): a free camera. While on (g_rfom_freecam, set by rfom_pcextra.cpp's photo
 * mode) the game keeps running with the game clock's step held at 0.1 ms (rfom_dt_min / rfom_dt_max), so the
 * scene keeps being drawn but nothing moves, and the player camera's view matrix is replaced here.
 * game.elf func_000B54B4 (r3 = camera, r4 = 4x4 view matrix, row vectors) stores the view at camera+0x80, its
 * inverse (the camera's world matrix: rows right, up, axis, position) at +0x40, then the culling planes.
 * The player view calls it from func_0001AEC4 for the world camera (view+0x1180, LR 0x0001B090) and then the
 * first-person weapon camera (view+0x1480, LR 0x0001B0A8) with the same stack buffer, so replacing the buffer
 * on the first call moves both (the gun stays where the player stands). Culling and LOD follow the new camera. */
extern "C" volatile int g_rfom_freecam = 0;
namespace {
std::mutex g_fc_mu;
struct FreeCam {
    bool have = false;
    double p[3] = { 0, 0, 0 }, ax[3][3] = {};          /* position, rows right / up / axis (camera = view^-1) */
    double mv[3] = { 0, 0, 0 }, dyaw = 0, dpitch = 0;   /* pending input */
} g_fc;
bool fc_inv4(const double* m, double* o)
{
    double a[4][8];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 8; c++) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; c++) {
        int pv = c;
        for (int r = c + 1; r < 4; r++) if (std::fabs(a[r][c]) > std::fabs(a[pv][c])) pv = r;
        if (std::fabs(a[pv][c]) < 1e-12) return false;
        if (pv != c) for (int k = 0; k < 8; k++) std::swap(a[c][k], a[pv][k]);
        const double d = a[c][c];
        for (int k = 0; k < 8; k++) a[c][k] /= d;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) o[r * 4 + c] = a[r][c + 4];
    return true;
}
void fc_rot(double v[3], const double k[3], double a)
{
    const double c = std::cos(a), s = std::sin(a), d = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    const double cr[3] = { k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0] };
    for (int i = 0; i < 3; i++) v[i] = v[i] * c + cr[i] * s + k[i] * d * (1.0 - c);
}
void fc_norm(double v[3])
{
    const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-9) for (int i = 0; i < 3; i++) v[i] /= l;
}
float fc_f(uint32_t a) { const uint32_t b = vm_read32(a); float f; memcpy(&f, &b, 4); return f; }
void fc_read(uint32_t m, double* o) { for (int i = 0; i < 16; i++) o[i] = (double)fc_f(m + 4u * (uint32_t)i); }
void fc_write(uint32_t m, const double* v)
{
    for (int i = 0; i < 16; i++) { const float f = (float)v[i]; uint32_t b; memcpy(&b, &f, 4); vm_write32(m + 4u * (uint32_t)i, b); }
}
}
extern "C" void rfom_freecam_input(double right, double up, double fwd, double dyaw, double dpitch)
{
    std::lock_guard<std::mutex> lk(g_fc_mu);
    if (!g_rfom_freecam) return;
    g_fc.mv[0] += right; g_fc.mv[1] += up; g_fc.mv[2] += fwd; g_fc.dyaw += dyaw; g_fc.dpitch += dpitch;
}
/* func_000B54B4 entry (tools/hooks/game.json). */
extern "C" void rfom_freecam_hook(ppu_context* ctx)
{
    if (!g_rfom_freecam) {
        if (g_fc.have) { std::lock_guard<std::mutex> lk(g_fc_mu); g_fc.have = false; g_fc.mv[0] = g_fc.mv[1] = g_fc.mv[2] = g_fc.dyaw = g_fc.dpitch = 0.0; }
        return;
    }
    if ((uint32_t)ctx->lr != 0x0001B090u) return;   /* the world camera's call in func_0001AEC4 */
    const uint32_t m = (uint32_t)ctx->gpr[4];
    if (!m) return;
    std::lock_guard<std::mutex> lk(g_fc_mu);
    double v[16], w[16];
    fc_read(m, v);
    if (!fc_inv4(v, w)) return;
    if (!g_fc.have) {
        for (int j = 0; j < 3; j++) { for (int i = 0; i < 3; i++) g_fc.ax[j][i] = w[4 * j + i]; fc_norm(g_fc.ax[j]); }
        g_fc.p[0] = w[12]; g_fc.p[1] = w[13]; g_fc.p[2] = w[14];
        g_fc.mv[0] = g_fc.mv[1] = g_fc.mv[2] = g_fc.dyaw = g_fc.dpitch = 0.0;
        g_fc.have = true;
        fprintf(stderr, "[freecam] on at (%.2f, %.2f, %.2f) axis (%.3f, %.3f, %.3f) up (%.3f, %.3f, %.3f)\n", g_fc.p[0], g_fc.p[1], g_fc.p[2],
                g_fc.ax[2][0], g_fc.ax[2][1], g_fc.ax[2][2], g_fc.ax[1][0], g_fc.ax[1][1], g_fc.ax[1][2]);
    }
    double (*ax)[3] = g_fc.ax;
    if (g_fc.dyaw != 0.0) { const double wy[3] = { 0, 1, 0 }; for (int j = 0; j < 3; j++) fc_rot(ax[j], wy, g_fc.dyaw); }
    if (g_fc.dpitch != 0.0) {
        double y2[3] = { ax[1][0], ax[1][1], ax[1][2] }, z2[3] = { ax[2][0], ax[2][1], ax[2][2] };
        fc_rot(y2, ax[0], g_fc.dpitch); fc_rot(z2, ax[0], g_fc.dpitch);
        if (std::fabs(z2[1]) < 0.995 && y2[1] * ax[1][1] > 0.0)
            for (int i = 0; i < 3; i++) { ax[1][i] = y2[i]; ax[2][i] = z2[i]; }
    }
    {
        fc_norm(ax[2]);
        double d = ax[0][0] * ax[2][0] + ax[0][1] * ax[2][1] + ax[0][2] * ax[2][2];
        for (int i = 0; i < 3; i++) ax[0][i] -= d * ax[2][i];
        fc_norm(ax[0]);
        d = ax[1][0] * ax[2][0] + ax[1][1] * ax[2][1] + ax[1][2] * ax[2][2];
        const double e = ax[1][0] * ax[0][0] + ax[1][1] * ax[0][1] + ax[1][2] * ax[0][2];
        for (int i = 0; i < 3; i++) ax[1][i] -= d * ax[2][i] + e * ax[0][i];
        fc_norm(ax[1]);
    }
    for (int i = 0; i < 3; i++) g_fc.p[i] += ax[0][i] * g_fc.mv[0] + ax[1][i] * g_fc.mv[1] + RFOM_FC_FWD * ax[2][i] * g_fc.mv[2];
    g_fc.mv[0] = g_fc.mv[1] = g_fc.mv[2] = g_fc.dyaw = g_fc.dpitch = 0.0;
    const double w1[16] = { ax[0][0], ax[0][1], ax[0][2], w[3], ax[1][0], ax[1][1], ax[1][2], w[7],
                            ax[2][0], ax[2][1], ax[2][2], w[11], g_fc.p[0], g_fc.p[1], g_fc.p[2], w[15] };
    double v1[16];
    if (!fc_inv4(w1, v1)) return;
    fc_write(m, v1);
}
