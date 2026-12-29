#pragma once

#include "rsx_draw_engine.h"
/* Include CE first: use its texture layout declarations, not the old runtime. */
#include "../ps3recomp/libs/video/r1_hd_ui.h"
#include <io.h>

enum { R1_CE_PACK_LIMIT = 32768, R1_CE_PATH = 512 };
typedef struct {
    uint64_t key;
    unsigned order;
    char path[R1_CE_PATH];
    rsx_texture_standin answer;
    int failed;
} r1_ce_pack_entry;

typedef struct {
    r1_ce_pack_entry *entries;
    unsigned count;
    size_t remaining;
} r1_ce_pack;

static int r1_ce_pack_compare(const void *a, const void *b)
{
    const r1_ce_pack_entry *x = (const r1_ce_pack_entry *)a;
    const r1_ce_pack_entry *y = (const r1_ce_pack_entry *)b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return (int)x->order - (int)y->order;
}

static void r1_ce_pack_scan(r1_ce_pack *pack, const char *dir)
{
    char pattern[R1_CE_PATH];
    struct __finddata64_t f;
    int len = snprintf(pattern, sizeof pattern, "%s\\*.dds", dir);
    if (len < 0 || len >= R1_CE_PATH) return;
    intptr_t search = _findfirst64(pattern, &f);
    if (search == -1) return;
    for (unsigned i = 0; i < R1_CE_PACK_LIMIT && pack->count < R1_CE_PACK_LIMIT;
         ++i) {
        if (i && _findnext64(search, &f)) break;
        if ((f.attrib & _A_SUBDIR) || strspn(f.name, "0123456789abcdefABCDEF") != 16 ||
            f.name[16] != '_' || _stricmp(f.name + strlen(f.name) - 4, ".dds")) continue;
        r1_ce_pack_entry *e = pack->entries + pack->count;
        len = snprintf(e->path, sizeof e->path, "%s\\%s", dir, f.name);
        if (len < 0 || len >= R1_CE_PATH) continue;
        e->key = strtoull(f.name, NULL, 16);
        e->order = pack->count++;
    }
    _findclose(search);
}

/* CE identifies cached answers by pointer. Never recycle a published buffer. */
static int r1_ce_pack_load(r1_ce_pack *pack, r1_ce_pack_entry *e, u32 fmt,
                           u32 w, u32 h, u32 nm, rsx_texture_standin *out)
{
    if (e->failed) return 0;
    if (!e->answer.bytes) {
        e->failed = 1;
        FILE *fp = fopen(e->path, "rb");
        if (!fp) return 0;
        r1hd_dds dds;
        char why[128];
        const long length = fseek(fp, 0, SEEK_END) ? -1L : ftell(fp);
        if (length < 128 || (size_t)length > pack->remaining ||
            (size_t)length > (96u << 20) || fseek(fp, 0, SEEK_SET)) {
            fclose(fp);
            return 0;
        }
        uint8_t *file = (uint8_t *)malloc((size_t)length);
        if (!file || fread(file, 1, length, fp) != (size_t)length) {
            fclose(fp);
            free(file);
            return 0;
        }
        fclose(fp);
        uint32_t hdr[32];
        memcpy(hdr, file, 128);
        if (hdr[1] != 124 || hdr[19] != 32 || hdr[28] || hdr[6] > 1 ||
            ((hdr[2] & 0x20000) ? hdr[7] : 1u) != nm ||
            !r1hd_dds_check(file, (size_t)length, w, h, fmt, nm, &dds, why, sizeof why) ||
            dds.off[nm-1] + dds.size[nm-1] != (size_t)length) {
            free(file);
            return 0;
        }
        if (!r1hd_is_dxt(fmt)) {
            /* DDS BGRA/RGBA -> linear guest A,R,G,B, including lower levels. */
            for (long i = 128; i < length; i += 4) {
                uint8_t *p = file + i;
                const uint8_t r = p[dds.bgra ? 2 : 0], b = p[dds.bgra ? 0 : 2];
                p[0] = p[3]; p[2] = p[1]; p[1] = r; p[3] = b;
            }
        }
        pack->remaining -= (size_t)length;
        e->answer.bytes = file + 128;
        e->answer.fmt = r1hd_base(fmt) | R1HD_LN;
        e->answer.w = hdr[4];
        e->answer.h = hdr[3];
        e->answer.levels = nm;
        static unsigned loaded;
        if (r1hd_milestone(++loaded))
            fprintf(stderr, "[r1 hd] loaded %u: %016llx %ux%u -> %ux%u\n",
                    loaded, (unsigned long long)e->key, w, h, hdr[4], hdr[3]);
        /* Zero pitch and flags: packed rows, original chain and sampler. */
        e->failed = 0;
    }
    *out = e->answer;
    return 1;
}

static int r1_ce_pack_lookup(void *user, u32 fmt, u32 w, u32 h, u32 levels,
                             const u8 *bytes, u32 span, rsx_texture_standin *out)
{
    r1_ce_pack *pack = (r1_ce_pack *)user;
    if (!pack || !bytes || !out || fmt > 255 || !levels || levels > R1HD_MAX_LEVELS ||
        r1hd_ineligible(fmt, w, h, 0, rsx_texture_argb_is_rgba())) return 0;
    const rsx_texture_standin_ctx *ctx = rsx_draw_engine_standin_ctx();
    if (!ctx) return 0;
    u32 row = r1hd_level_row(fmt, w);
    /* Unlike CE, R1 also includes linear DXT padding on single-level images. */
    if (levels == 1 && (fmt & R1HD_LN) && ctx->pitch > row) row = ctx->pitch;
    const uint64_t n0 = (uint64_t)row * r1hd_level_rows(fmt, h);
    if (n0 > span || n0 > R1HD_MAX_LEVEL0) return 0;
    const u32 nm = r1hd_upload_mips(fmt, w, h, levels, 0, 1);
    const int bc = r1hd_is_dxt(fmt);
    const u32 bb = r1hd_block_bytes(fmt);
    if (r1hd_key_bytes((u32)n0, w, h, nm, bc, bb) > span) return 0;
    const uint64_t key = r1hd_hash(bytes, (u32)n0, w, h, fmt, nm, bc, bb);
    unsigned lo = 0, hi = pack->count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (pack->entries[mid].key < key) lo = mid + 1;
        else hi = mid;
    }
    return lo < pack->count && pack->entries[lo].key == key &&
           r1_ce_pack_load(pack, pack->entries + lo, fmt, w, h, nm, out);
}

/* Call once before FIFO startup. CE has no getter: only the title's slot
 * owner can affirm it is unused. Disabled/empty packs never touch the slot. */
static int r1_ce_texpack_install(int slot_free)
{
    static r1_ce_pack pack;
    if (!slot_free || pack.entries) return 0;
    const char *ui = getenv("RSX_HD_UI"), *world = getenv("RSX_TEXTURES_HD");
    char dir[R1_CE_PATH];
    int have_ui = ui && strlen(ui) < sizeof dir && r1hd_env_dir(ui, dir, sizeof dir);
    int have_world = world && *world && strcmp(world, "0") && _stricmp(world, "off");
    if (!have_ui && !have_world) return 0;
    pack.entries = (r1_ce_pack_entry *)calloc(R1_CE_PACK_LIMIT, sizeof *pack.entries);
    if (!pack.entries) return 0;
    if (have_ui) r1_ce_pack_scan(&pack, dir);
    if (have_world) r1_ce_pack_scan(&pack, !strcmp(world, "1") || !_stricmp(world, "on")
                                    ? "textures_hd\\world" : world);
    if (!pack.count) {
        free(pack.entries);
        pack.entries = NULL;
        return 0;
    }
    qsort(pack.entries, pack.count, sizeof *pack.entries, r1_ce_pack_compare);
    pack.remaining = r1hd_cache_budget(getenv("RSX_HD_UI_CACHE_MB"));
    fprintf(stderr, "[r1 hd] indexed %u replacement textures\n", pack.count);
    rsx_draw_engine_set_texture_standin(r1_ce_pack_lookup, &pack);
    return 1;
}
