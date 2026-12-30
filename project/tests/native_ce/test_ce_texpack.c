#include "../../r1_ce_title.h"
#include <direct.h>
#include <process.h>

static rsx_texture_standin_ctx ctx;
static rsx_texture_standin_fn provider;
static void *owner;
static unsigned installs;

const rsx_texture_standin_ctx *rsx_draw_engine_standin_ctx(void) { return &ctx; }
void rsx_draw_engine_set_texture_standin(rsx_texture_standin_fn fn, void *user)
{
    provider = fn;
    owner = user;
    ++installs;
}

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static int fixture(char *name, const char *dir, uint64_t key, int rgb, size_t size)
{
    uint32_t data[32 + 256] = {0};
    data[0] = 0x20534444; data[1] = 124;
    data[2] = rgb ? 0x100f : 0xa1007;
    data[3] = data[4] = 16;
    data[5] = rgb ? 64 : 128;
    data[7] = rgb ? 1 : 2;
    data[19] = 32;
    data[20] = rgb ? 0x41 : 4;
    if (rgb) {
        data[22] = 32; data[23] = 0xff0000; data[24] = 0xff00;
        data[25] = 0xff; data[26] = 0xff000000;
    } else data[21] = 0x31545844;
    data[27] = rgb ? 0x1000 : 0x401008;
    data[32] = 0x11223344;
    snprintf(name, 128, "%s\\%016llx_16x16_%s.dds", dir,
             (unsigned long long)key, rgb ? "A8R8G8B8_m1" : "DXT1_m2");
    FILE *fp = fopen(name, "wb");
    CHECK(fp && fwrite(data, 1, size, fp) == size);
    return fclose(fp);
}

/* V15: a same-size RSX_TEXPACK DDS of `levels` levels filled with `fill + level`. */
static int tp_dds(const char *path, u32 w, u32 h, u32 fmt, uint32_t fourcc, u32 levels, size_t cut)
{
    uint32_t hdr[32];
    u8 data[4096] = {0};
    r1hd_dds_header(hdr, w, h, fmt, levels);
    hdr[21] = fourcc;
    size_t n = 0;
    for (u32 l = 0, lw = w, lh = h; l < levels; ++l) {
        const size_t sz = r1hd_level_size(fmt, lw, lh);
        memset(data + n, 0xa0 + (int)l, sz);
        n += sz;
        lw = lw > 1 ? lw / 2 : 1; lh = lh > 1 ? lh / 2 : 1;
    }
    if (cut) n = cut;
    FILE *fp = fopen(path, "wb");
    CHECK(fp && fwrite(hdr, 1, 128, fp) == 128 && fwrite(data, 1, n, fp) == n);
    return fclose(fp);
}

static size_t slurp(const char *path, u8 *buf, size_t cap)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    size_t n = fread(buf, 1, cap, fp);
    fclose(fp);
    return n;
}

static uint64_t key_of(const u8 *p, u32 avail, u32 fmt, u32 w, u32 h, u32 levels, u32 pitch)
{
    uint64_t key = 0;
    r1hd_texture_key(p, avail, fmt, w, h, levels, pitch, 0, 1, &key, NULL, NULL);
    return key;
}

int main(int argc, char **argv)
{
    if (argc == 3) {
        _putenv_s("RSX_HD_UI", argv[1]);
        _putenv_s("RSX_TEXTURES_HD", argv[2]);
        CHECK(r1_ce_install_providers(1));
        r1_ce_pack *p = (r1_ce_pack *)owner;
        printf("Indexed %u DDS files\n", p->count);
        unsigned checked = 0;
        rsx_texture_standin sample = {0};
        for (unsigned i = 0; i < p->count; ++i) {
            r1_ce_pack_entry *e = &p->entries[i];
            if (e->key == 0x00003376faf96d8dull) {
                CHECK(r1_ce_pack_load(p, e, 0x88, 32, 32, 4, &sample));
                CHECK(sample.w == 128 && sample.h == 128);
                checked |= 1;
            }
            if (e->key == 0x0008eaa97f047e6aull) {
                CHECK(r1_ce_pack_load(p, e, 0x86, 512, 512, 8, &sample));
                CHECK(sample.w == 1024 && sample.h == 1024);
                checked |= 2;
            }
        }
        CHECK(checked == 3);
        puts("Installed UI and world DDS samples passed");
        return 0;
    }
    char dir[64], dxt[128], argb[128], bad[128];
    snprintf(dir, sizeof dir, "r1_ce_pack_%d", _getpid());
    CHECK(!_mkdir(dir));
    _putenv_s("RSX_HD_UI", "off");
    _putenv_s("RSX_TEXTURES_HD", "0");
    _putenv_s("TEX_RGBA", "0");
    CHECK(!r1_ce_texpack_install(1) && !installs);
    _putenv_s("RSX_TEXTURES_HD", dir);
    CHECK(!r1_ce_texpack_install(1) && !installs);
    u8 src[320] = {0};
    uint64_t key;
    CHECK(r1hd_texture_key(src, 40, 0x86, 8, 8, 4, 0, 0, 1, &key, NULL, NULL));
    CHECK(!fixture(dxt, dir, key, 0, 288));
    CHECK(r1hd_texture_key(src, 320, 0xa5, 8, 8, 1, 40, 0, 1, &key, NULL, NULL));
    CHECK(!fixture(argb, dir, key, 1, 1152));
    src[39] = 1;
    CHECK(r1hd_texture_key(src, 40, 0x86, 8, 8, 4, 0, 0, 1, &key, NULL, NULL));
    CHECK(!fixture(bad, dir, key, 0, 287));
    r1_ce_pack small = {0};
    r1_ce_pack_entry entry = {0};
    rsx_texture_standin out = {0};
    strcpy(entry.path, dxt);
    small.remaining = 287;
    CHECK(!r1_ce_pack_load(&small, &entry, 0x86, 8, 8, 2, &out));
    CHECK(!out.bytes && small.remaining == 287);
    _putenv_s("RFOM_WATER_SHADER", "1");
    _putenv_s("RSX_FSR", "2");
    /* V15 fixtures: RSX_TEXPACK in <dir>\tp (and a sub-folder), RSX_TEXDUMP in <dir>\dump. */
    char tp[96], tpsub[128], dump[96], path[256], line[1024];
    snprintf(tp, sizeof tp, "%s\\tp", dir);
    snprintf(tpsub, sizeof tpsub, "%s\\a\\b", tp);
    snprintf(dump, sizeof dump, "%s\\dump", dir);
    snprintf(path, sizeof path, "%s\\a", tp);
    CHECK(!_mkdir(tp) && !_mkdir(path) && !_mkdir(tpsub) && !_mkdir(dump));
    u8 ga[168], gb[64], gc[84], gd[84], ge[32], gf[48], gg[80], gh[32], gj[32], gk[32], gm[40], gn[64], gq[32], zero[40] = {0};
    for (unsigned i = 0; i < sizeof ga; ++i) ga[i] = (u8)(i * 7 + 3);
    for (unsigned i = 0; i < sizeof gb; ++i) gb[i] = (u8)(i * 5 + 1);
    for (unsigned i = 0; i < sizeof gc; ++i) gc[i] = (u8)(i * 3 + 2);
    for (unsigned i = 0; i < sizeof gd; ++i) gd[i] = (u8)(i * 11 + 9);
    for (unsigned i = 0; i < sizeof ge; ++i) ge[i] = (u8)(i * 13 + 4);
    for (unsigned i = 0; i < sizeof gf; ++i) gf[i] = (u8)(i * 17 + 6);
    for (unsigned i = 0; i < sizeof gg; ++i) gg[i] = (u8)(i * 19 + 8);
    for (unsigned i = 0; i < sizeof gh; ++i) gh[i] = (u8)(i * 23 + 5);
    for (unsigned i = 0; i < sizeof gj; ++i) gj[i] = (u8)(i * 29 + 7);
    for (unsigned i = 0; i < sizeof gk; ++i) gk[i] = (u8)(i * 31 + 2);
    for (unsigned i = 0; i < sizeof gm; ++i) gm[i] = (u8)(i * 37 + 1);
    for (unsigned i = 0; i < sizeof gn; ++i) gn[i] = (u8)(i * 41 + 3);
    for (unsigned i = 0; i < sizeof gq; ++i) gq[i] = (u8)(i * 43 + 5);
    const uint64_t ka = key_of(ga, 168, 0x86, 16, 16, 3, 0), kb = key_of(gb, 64, 0x88, 8, 8, 1, 0);
    const uint64_t kc = key_of(gc, 84, 0x85, 4, 4, 3, 0), kd = key_of(gd, 84, 0x85, 4, 4, 3, 0);
    const uint64_t ke = key_of(ge, 32, 0x86, 8, 8, 1, 0), kf = r1hd_hash(gf, 48, 8, 8, 0xa6, 1, 1, 8);   /* padded rows: 2 x 24 */
    const uint64_t kg = key_of(gg, 80, 0xa5, 4, 4, 1, 20), kh = key_of(gh, 32, 0x86, 8, 8, 1, 0);
    const uint64_t kz = key_of(zero, 40, 0x86, 8, 8, 4, 0), kbad = key;
    const uint64_t kj = key_of(gj, 32, 0x86, 8, 8, 1, 0), kk = key_of(gk, 32, 0x86, 8, 8, 1, 0);
    const uint64_t km = key_of(gm, 40, 0xc6, 8, 8, 4, 0), kn = key_of(gn, 64, 0x87, 8, 8, 1, 0);
    const uint64_t kq = key_of(gq, 32, 0x86, 8, 8, 1, 0);
    /* A: DXT1 with 2 of its 3 levels (the third stays the game's), in a sub-folder. */
    snprintf(path, sizeof path, "%s\\%016llx_16x16.dds", tpsub, (unsigned long long)ka);
    CHECK(!tp_dds(path, 16, 16, 0x86, 0x31545844, 2, 168));   /* + 8 bytes past its 2 levels */
    /* B: DXT5 guest, DXT4 file. */
    snprintf(path, sizeof path, "%s\\%016llX.DDS", tp, (unsigned long long)kb);
    CHECK(!tp_dds(path, 8, 8, 0x88, 0x34545844, 1, 0));
    /* C: A8R8G8B8 swizzled 4x4 with 3 levels from a PNG. */
    u8 png[64];
    for (unsigned i = 0; i < 64; ++i) png[i] = (u8)((i * 2654435761u) >> 13);   /* box sums with every remainder */
    snprintf(path, sizeof path, "%s\\%016llx.png", tp, (unsigned long long)kc);
    CHECK(stbi_write_png(path, 4, 4, 4, png, 16));
    /* D: wrong size PNG. */
    u8 big[256] = {0};
    snprintf(path, sizeof path, "%s\\%016llx_x.png", tp, (unsigned long long)kd);
    CHECK(stbi_write_png(path, 8, 8, 4, big, 32));
    /* E: an HD file that does not fit (2 levels for a 1-level texture), then a same-size one. */
    CHECK(!fixture(path, dir, ke, 0, 288));
    snprintf(path, sizeof path, "%s\\%016llx.dds", tp, (unsigned long long)ke);
    CHECK(!tp_dds(path, 8, 8, 0x86, 0x31545844, 1, 0));
    /* Z: the HD DXT fixture's key: HD wins. */
    snprintf(path, sizeof path, "%s\\%016llx.dds", tp, (unsigned long long)kz);
    CHECK(!tp_dds(path, 8, 8, 0x86, 0x31545844, 2, 0));
    /* J: another size; K: level 0 cut short. Both keep the game's texture. */
    snprintf(path, sizeof path, "%s\\%016llx.dds", tp, (unsigned long long)kj);
    CHECK(!tp_dds(path, 16, 8, 0x86, 0x31545844, 1, 0));
    snprintf(path, sizeof path, "%s\\%016llx.dds", tp, (unsigned long long)kk);
    CHECK(!tp_dds(path, 8, 8, 0x86, 0x31545844, 1, 16));
    /* M: an HD file for an unnormalized (UN) texture: never HD, and no TP file -> the game's. */
    char hdm[128];
    CHECK(!fixture(hdm, dir, km, 0, 288));
    /* N: DXT3 guest, DXT2 file. Q: a PNG for a DXT guest. */
    snprintf(path, sizeof path, "%s\\%016llx.dds", tp, (unsigned long long)kn);
    CHECK(!tp_dds(path, 8, 8, 0x87, 0x32545844, 1, 0));
    snprintf(path, sizeof path, "%s\\%016llx.png", tp, (unsigned long long)kq);
    CHECK(stbi_write_png(path, 8, 8, 4, big, 32));
    /* Not a pack file: no 16 hex digits, wrong extension. */
    snprintf(path, sizeof path, "%s\\00000000000000zz.dds", tp);
    CHECK(!tp_dds(path, 8, 8, 0x86, 0x31545844, 1, 0));
    /* H: listed by an earlier run, never dumped again. */
    snprintf(path, sizeof path, "%s\\manifest.tsv", dump);
    FILE *mf = fopen(path, "w");
    CHECK(mf && fprintf(mf, "# old\n%016llx\t8\t8\tDXT1\t1\tx.dds\n", (unsigned long long)kh) > 0 && !fclose(mf));
    _putenv_s("RSX_TEXPACK", tp);
    _putenv_s("RSX_TEXDUMP", dump);
    CHECK(!r1_ce_install_providers(0) && !installs);
    CHECK(r1_ce_install_providers(1) == 1 && installs == 1);
    CHECK(((r1_ce_pack *)owner)->count == 5 + 10 && ((r1_ce_pack *)owner)->dump);
    CHECK(!r1_ce_install_providers(1) && installs == 1);
    CHECK(!provider(owner, 0x86, 8, 8, 4, src, 40, &out));
    src[39] = 0;
    CHECK(!provider(owner, 0x86, 8, 8, 4, src, 39, &out));
    CHECK(provider(owner, 0x86, 8, 8, 4, src, 40, &out));
    CHECK(out.w == 16 && out.h == 16 && out.levels == 2 && out.fmt == 0xa6);
    const u8 *first = out.bytes;
    CHECK(!remove(dxt));
    ctx.pitch = 0xffffffff;
    CHECK(!provider(owner, 0xa5, 8, 8, 1, src, 320, &out));
    ctx.pitch = 40;
    CHECK(!provider(owner, 0xa5, 8, 8, 1, src, 319, &out));
    CHECK(provider(owner, 0xa5, 8, 8, 1, src, 320, &out));
    CHECK(!memcmp(out.bytes, "\x11\x22\x33\x44", 4));
    CHECK(provider(owner, 0x86, 8, 8, 4, src, 40, &out));
    CHECK(out.bytes == first && first[0] == 0x44);
    /* V15 RSX_TEXPACK */
    ctx.pitch = 0;
    CHECK(provider(owner, 0x86, 16, 16, 3, ga, 168, &out));
    CHECK(out.w == 16 && out.h == 16 && out.levels == 3 && out.fmt == 0xa6 && !out.pitch);
    CHECK(out.bytes[0] == 0xa0 && out.bytes[127] == 0xa0 && out.bytes[128] == 0xa1 &&
          out.bytes[159] == 0xa1 && !memcmp(out.bytes + 160, ga + 160, 8));
    CHECK(!provider(owner, 0x86, 16, 16, 3, ga, 167, &out));
    {   /* over the RSX_HD_UI_CACHE_MB budget: the game's (and dumped); later it fits and is charged */
        r1_ce_pack *pk = (r1_ce_pack *)owner;
        const size_t r = pk->remaining;
        pk->remaining = 63;
        CHECK(!provider(owner, 0x88, 8, 8, 1, gb, 64, &out));
        pk->remaining = r;
        CHECK(provider(owner, 0x88, 8, 8, 1, gb, 64, &out) && pk->remaining == r - 64);
    }
    CHECK(out.fmt == 0xa8 && out.levels == 1 && out.bytes[0] == 0xa0 && out.bytes[63] == 0xa0);
    CHECK(provider(owner, 0x85, 4, 4, 3, gc, 84, &out));
    CHECK(out.w == 4 && out.h == 4 && out.levels == 3 && out.fmt == 0xa5);
    {
        u8 want[84], l1[16];
        for (unsigned i = 0; i < 16; ++i) {
            const u8 *p = png + i * 4;
            want[i * 4] = p[3]; want[i * 4 + 1] = p[0]; want[i * 4 + 2] = p[1]; want[i * 4 + 3] = p[2];
        }
        for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < 2; ++x) for (unsigned c = 0; c < 4; ++c) {
            unsigned s = png[((2 * y) * 4 + 2 * x) * 4 + c] + png[((2 * y) * 4 + 2 * x + 1) * 4 + c] +
                         png[((2 * y + 1) * 4 + 2 * x) * 4 + c] + png[((2 * y + 1) * 4 + 2 * x + 1) * 4 + c];
            l1[(y * 2 + x) * 4 + c] = (u8)((s + 2) / 4);
        }
        for (unsigned i = 0; i < 4; ++i) {
            const u8 *p = l1 + i * 4;
            want[64 + i * 4] = p[3]; want[65 + i * 4] = p[0]; want[66 + i * 4] = p[1]; want[67 + i * 4] = p[2];
        }
        for (unsigned c = 0; c < 4; ++c)
            want[80 + (c + 1) % 4] = (u8)((l1[c] + l1[4 + c] + l1[8 + c] + l1[12 + c] + 2) / 4);
        CHECK(!memcmp(out.bytes, want, 84));
    }
    CHECK(!provider(owner, 0x85, 4, 4, 3, gd, 84, &out));
    CHECK(provider(owner, 0x86, 8, 8, 1, ge, 32, &out));
    CHECK(out.w == 8 && out.levels == 1 && out.bytes[0] == 0xa0);
    CHECK(!provider(owner, 0x86, 8, 8, 1, gj, 32, &out));
    CHECK(!provider(owner, 0x86, 8, 8, 1, gk, 32, &out));
    CHECK(!provider(owner, 0xc6, 8, 8, 4, gm, 40, &out));
    CHECK(provider(owner, 0x87, 8, 8, 1, gn, 64, &out));
    CHECK(out.fmt == 0xa7 && out.bytes[0] == 0xa0 && out.bytes[63] == 0xa0);
    CHECK(!provider(owner, 0x86, 8, 8, 1, gq, 32, &out));
    /* V15 RSX_TEXDUMP: unmatched textures only, once per key. */
    ctx.pitch = 24;
    CHECK(!provider(owner, 0xa6, 8, 8, 1, gf, 48, &out));
    CHECK(!provider(owner, 0xa6, 8, 8, 1, gf, 48, &out));
    ctx.pitch = 20;
    CHECK(!provider(owner, 0xa5, 4, 4, 1, gg, 80, &out));
    ctx.pitch = 0;
    CHECK(!provider(owner, 0x86, 8, 8, 1, gh, 32, &out));
    snprintf(path, sizeof path, "%s\\%016llx_8x8_86_m1.dds", dump, (unsigned long long)kh);
    CHECK(_access(path, 0));
    snprintf(path, sizeof path, "%s\\%016llx_16x16_86_m3.dds", dump, (unsigned long long)ka);
    CHECK(_access(path, 0));
    {
        u8 file[512];
        uint32_t hdr[32];
        snprintf(path, sizeof path, "%s\\%016llx_8x8_86_m2.dds", dump, (unsigned long long)kbad);
        CHECK(slurp(path, file, sizeof file) == 128 + 32 + 8);   /* both levels */
        r1hd_dds_header(hdr, 8, 8, 0xa6, 1);
        snprintf(path, sizeof path, "%s\\%016llx_8x8_a6_m1.dds", dump, (unsigned long long)kf);
        CHECK(slurp(path, file, sizeof file) == 160 && !memcmp(file, hdr, 128) &&
              !memcmp(file + 128, gf, 16) && !memcmp(file + 144, gf + 24, 16));
        snprintf(path, sizeof path, "%s\\%016llx_4x4_a5_m1.png", dump, (unsigned long long)kg);
        int iw = 0, ih = 0, ic = 0;
        u8 *px = stbi_load(path, &iw, &ih, &ic, 4);
        CHECK(px && iw == 4 && ih == 4);
        for (unsigned y = 0; y < 4; ++y) for (unsigned x = 0; x < 4; ++x) {
            const u8 *g = gg + y * 20 + x * 4, *q = px + (y * 4 + x) * 4;
            CHECK(q[0] == g[1] && q[1] == g[2] && q[2] == g[3] && q[3] == g[0]);
        }
        stbi_image_free(px);
        char want[1024];
        snprintf(want, sizeof want,
                 "# old\n%016llx\t8\t8\tDXT1\t1\tx.dds\n"
                 "%016llx\t8\t8\tDXT1\t2\t%016llx_8x8_86_m2.dds\n"
                 "%016llx\t8\t8\tDXT5\t1\t%016llx_8x8_88_m1.dds\n"
                 "%016llx\t4\t4\tRGBA8\t3\t%016llx_4x4_85_m3.png\n"
                 "%016llx\t8\t8\tDXT1\t1\t%016llx_8x8_86_m1.dds\n"
                 "%016llx\t8\t8\tDXT1\t1\t%016llx_8x8_86_m1.dds\n"
                 "%016llx\t8\t8\tDXT1\t2\t%016llx_8x8_c6_m2.dds\n"
                 "%016llx\t8\t8\tDXT1\t1\t%016llx_8x8_86_m1.dds\n"
                 "%016llx\t8\t8\tDXT1\t1\t%016llx_8x8_a6_m1.dds\n"
                 "%016llx\t4\t4\tRGBA8\t1\t%016llx_4x4_a5_m1.png\n",
                 (unsigned long long)kh, (unsigned long long)kbad, (unsigned long long)kbad,
                 (unsigned long long)kb, (unsigned long long)kb,
                 (unsigned long long)kd, (unsigned long long)kd, (unsigned long long)kj,
                 (unsigned long long)kj, (unsigned long long)kk, (unsigned long long)kk,
                 (unsigned long long)km, (unsigned long long)km, (unsigned long long)kq, (unsigned long long)kq, (unsigned long long)kf,
                 (unsigned long long)kf, (unsigned long long)kg, (unsigned long long)kg);
        snprintf(path, sizeof path, "%s\\manifest.tsv", dump);
        FILE *mt = fopen(path, "r");   /* text mode, as OLD writes it (CRLF) */
        CHECK(mt);
        const size_t n = fread(line, 1, sizeof line - 1, mt);
        fclose(mt);
        line[n] = 0;
        CHECK(!strcmp(line, want));
    }
    {
        char cmd[160];
        r1_ce_pack *pk = (r1_ce_pack *)owner;   /* the provider keeps manifest.tsv open */
        CHECK(pk->manifest && !fclose(pk->manifest));
        pk->manifest = NULL;
        snprintf(cmd, sizeof cmd, "rmdir /s /q %s\\tp %s\\dump", dir, dir);
        CHECK(!system(cmd));
        snprintf(path, sizeof path, "%s\\%016llx_16x16_DXT1_m2.dds", dir, (unsigned long long)ke);
        CHECK(!remove(path) && !remove(hdm));
    }
    CHECK(!remove(argb) && !remove(bad) && !_rmdir(dir));
    puts("R1 CE HD pack checks passed");
    return 0;
}
