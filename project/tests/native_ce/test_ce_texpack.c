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
    CHECK(!r1_ce_install_providers(0) && !installs);
    CHECK(r1_ce_install_providers(1) == 1 && installs == 1);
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
    CHECK(!remove(argb) && !remove(bad) && !_rmdir(dir));
    puts("R1 CE HD pack checks passed");
    return 0;
}
