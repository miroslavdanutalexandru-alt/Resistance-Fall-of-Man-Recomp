#pragma once

#include "rsx_draw_engine.h"
/* Include CE first: use its texture layout declarations, not the old runtime. */
#include "../ps3recomp/libs/video/r1_hd_ui.h"
#include <direct.h>
#include <io.h>

/* V15 (OLD rsx_texpack.inc): stb from CE's libs\codec, private to this unit. */
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#ifndef STBI_INCLUDE_STB_IMAGE_H
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#endif
#ifndef INCLUDE_STB_IMAGE_WRITE_H
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#endif
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

enum { R1_CE_PACK_LIMIT = 32768, R1_CE_PATH = 512 };
/* HD entries (RSX_HD_UI / RSX_TEXTURES_HD) are scanned first, so they win a key. */
enum { R1_CE_KIND_HD = 0, R1_CE_KIND_TP = 1 };
typedef struct {
    uint64_t key;
    unsigned order;
    char path[R1_CE_PATH];
    rsx_texture_standin answer;
    int failed;
    int kind;
} r1_ce_pack_entry;

typedef struct {
    r1_ce_pack_entry *entries;
    unsigned count;
    size_t remaining;
    unsigned replaced;
    /* RSX_TEXDUMP */
    int dump;
    char dump_dir[R1_CE_PATH];
    FILE *manifest;
    uint64_t *dumped;
    unsigned dumped_cap, dumped_n;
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

/* OLD tp_env_dir: 0 / off / unset = off; 1 / on = def; anything else = that folder. */
static int r1_ce_tp_env_dir(const char *name, const char *def, char *out, size_t outlen)
{
    const char *e = getenv(name);
    if (!e || !*e || !strcmp(e, "0") || !_stricmp(e, "off")) return 0;
    int len = snprintf(out, outlen, "%s", (!strcmp(e, "1") || !_stricmp(e, "on")) ? def : e);
    return len > 0 && (size_t)len < outlen;
}

/* RSX_TEXPACK: .png / .dds named by 16 leading hex digits, sub-folders 4 deep (OLD tp_scan). */
static void r1_ce_tp_scan(r1_ce_pack *pack, const char *dir, int depth)
{
    char pattern[R1_CE_PATH];
    struct __finddata64_t f;
    int len = snprintf(pattern, sizeof pattern, "%s\\*", dir);
    if (len < 0 || len >= R1_CE_PATH) return;
    intptr_t search = _findfirst64(pattern, &f);
    if (search == -1) return;
    do {
        if (pack->count >= R1_CE_PACK_LIMIT) break;
        if (f.name[0] == '.') continue;
        char full[R1_CE_PATH];
        len = snprintf(full, sizeof full, "%s\\%s", dir, f.name);
        if (len < 0 || len >= R1_CE_PATH) continue;
        if (f.attrib & _A_SUBDIR) {
            if (depth < 4) r1_ce_tp_scan(pack, full, depth + 1);
            continue;
        }
        const char *ext = strrchr(f.name, '.');
        uint64_t key;
        if (!ext || (_stricmp(ext, ".png") && _stricmp(ext, ".dds")) ||
            strlen(f.name) < 16 || !r1hd_key_of_name(f.name, &key)) continue;
        r1_ce_pack_entry *e = pack->entries + pack->count;
        memcpy(e->path, full, (size_t)len + 1);
        e->key = key;
        e->kind = R1_CE_KIND_TP;
        e->order = pack->count++;
    } while (!_findnext64(search, &f));
    _findclose(search);
}

static uint8_t *r1_ce_read_file(const char *path, size_t limit, size_t *size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    const long length = fseek(fp, 0, SEEK_END) ? -1L : ftell(fp);
    uint8_t *file = NULL;
    if (length > 0 && (size_t)length <= limit && !fseek(fp, 0, SEEK_SET) &&
        (file = (uint8_t *)malloc((size_t)length)) != NULL &&
        fread(file, 1, (size_t)length, fp) != (size_t)length) {
        free(file);
        file = NULL;
    }
    fclose(fp);
    if (file) *size = (size_t)length;
    return file;
}

/* OLD tp_load: a same-size replacement. DDS for DXT1/3/5 (DXT2/DXT4 accepted), levels it lacks
 * stay the game's; PNG for A8R8G8B8, lower levels made with a 2x2 box. Answer = linear guest bytes. */
static int r1_ce_tp_load(r1_ce_pack *pack, r1_ce_pack_entry *e, u32 fmt, u32 w, u32 h, u32 nm,
                         const u8 *guest, rsx_texture_standin *out)
{
    if (e->failed) return 0;
    if (!e->answer.bytes) {
        const char *ext = strrchr(e->path, '.');
        const int bc = r1hd_is_dxt(fmt);
        e->failed = 1;
        if (!ext || bc != !_stricmp(ext, ".dds")) goto skip;
        size_t total = 0, length = 0;
        u32 lw = w, lh = h;
        for (u32 l = 0; l < nm; ++l) {
            total += r1hd_level_size(fmt, lw, lh);
            lw = lw > 1 ? lw >> 1 : 1; lh = lh > 1 ? lh >> 1 : 1;
        }
        if (total > pack->remaining) { e->failed = 0; return 0; }   /* over RSX_HD_UI_CACHE_MB: the game's, not a bad file */
        uint8_t *file = r1_ce_read_file(e->path, 96u << 20, &length);
        uint8_t *buf = file ? (uint8_t *)malloc(total) : NULL;
        int ok = 0;
        if (buf && bc && length >= 128) {
            uint32_t hdr[32];
            memcpy(hdr, file, 128);
            const u32 f = r1hd_base(fmt);
            const uint32_t want = f == R1HD_DXT1 ? 0x31545844u : f == R1HD_DXT23 ? 0x33545844u : 0x35545844u;
            const int fmt_ok = hdr[21] == want || (f == R1HD_DXT23 && hdr[21] == 0x32545844u) ||
                               (f == R1HD_DXT45 && hdr[21] == 0x34545844u);
            if (hdr[0] == 0x20534444u && hdr[3] == h && hdr[4] == w && fmt_ok) {
                const u32 have = hdr[7] ? hdr[7] : 1;
                size_t o = 128, d = 0;
                int from_file = 1;
                lw = w; lh = h;
                ok = 1;
                for (u32 l = 0; l < nm; ++l) {
                    const size_t sz = r1hd_level_size(fmt, lw, lh);
                    if (from_file && (l >= have || o + sz > length)) from_file = 0;
                    if (!from_file && !l) { ok = 0; break; }
                    memcpy(buf + d, from_file ? file + o : guest + d, sz);
                    if (from_file) o += sz;
                    d += sz;
                    lw = lw > 1 ? lw >> 1 : 1; lh = lh > 1 ? lh >> 1 : 1;
                }
            }
        } else if (buf) {
            int iw = 0, ih = 0, ic = 0;
            uint8_t *px = stbi_load_from_memory(file, (int)length, &iw, &ih, &ic, 4);
            if (px && (u32)iw == w && (u32)ih == h) {
                memcpy(buf, px, (size_t)w * h * 4);
                uint8_t *cur = buf;
                lw = w; lh = h;
                for (u32 l = 1; l < nm; ++l) {
                    const u32 nw = lw > 1 ? lw / 2 : 1, nh = lh > 1 ? lh / 2 : 1;
                    uint8_t *dst = cur + (size_t)lw * lh * 4;
                    for (u32 y = 0; y < nh; ++y) for (u32 x = 0; x < nw; ++x) for (u32 c = 0; c < 4; ++c) {
                        u32 s = 0;
                        for (u32 dy = 0; dy < 2; ++dy) for (u32 dx = 0; dx < 2; ++dx) {
                            const u32 sy = (y * 2 + dy < lh) ? y * 2 + dy : lh - 1;
                            const u32 sx = (x * 2 + dx < lw) ? x * 2 + dx : lw - 1;
                            s += cur[((size_t)sy * lw + sx) * 4 + c];
                        }
                        dst[((size_t)y * nw + x) * 4 + c] = (uint8_t)((s + 2) / 4);
                    }
                    cur = dst; lw = nw; lh = nh;
                }
                if (!rsx_texture_argb_is_rgba()) {
                    /* R,G,B,A -> the guest's A,R,G,B, which the upload decodes back. */
                    for (size_t i = 0; i < total; i += 4) {
                        uint8_t *p = buf + i;
                        const uint8_t a = p[3];
                        p[3] = p[2]; p[2] = p[1]; p[1] = p[0]; p[0] = a;
                    }
                }
                ok = 1;
            } else if (px) {
                fprintf(stderr, "[texpack] %s: %dx%d, the game texture is %ux%u -- skipped\n",
                        e->path, iw, ih, w, h);
            }
            if (px) stbi_image_free(px);
        }
        free(file);
        if (!ok) {
            free(buf);
            goto skip;
        }
        pack->remaining -= total;
        e->answer.bytes = buf;
        e->answer.fmt = fmt | R1HD_LN;
        e->answer.w = w;
        e->answer.h = h;
        e->answer.levels = nm;
        e->failed = 0;
    }
    *out = e->answer;
    if (pack->replaced++ < 4 || (pack->replaced % 1000) == 0)
        fprintf(stderr, "[texpack] replaced %u textures (latest %s)\n", pack->replaced, e->path);
    return 1;
skip:
    fprintf(stderr, "[texpack] %s does not match the game texture (%ux%u) -- skipped\n", e->path, w, h);
    return 0;
}

/* OLD tp_dumped_insert: 0 when the key was dumped (or listed in manifest.tsv) before. */
static int r1_ce_dumped_insert(r1_ce_pack *pack, uint64_t hv)
{
    if (pack->dumped_n * 2 >= pack->dumped_cap) {
        const unsigned nc = pack->dumped_cap ? pack->dumped_cap * 2 : 4096;
        uint64_t *nt = (uint64_t *)calloc(nc, sizeof(uint64_t));
        if (!nt) return 0;
        for (unsigned i = 0; i < pack->dumped_cap; i++) if (pack->dumped[i]) {
            unsigned j = (unsigned)(pack->dumped[i] * 0x9E3779B97F4A7C15ull >> 40) & (nc - 1);
            while (nt[j]) j = (j + 1) & (nc - 1);
            nt[j] = pack->dumped[i];
        }
        free(pack->dumped);
        pack->dumped = nt;
        pack->dumped_cap = nc;
    }
    if (!hv) hv = 1;
    unsigned j = (unsigned)(hv * 0x9E3779B97F4A7C15ull >> 40) & (pack->dumped_cap - 1);
    while (pack->dumped[j]) {
        if (pack->dumped[j] == hv) return 0;
        j = (j + 1) & (pack->dumped_cap - 1);
    }
    pack->dumped[j] = hv;
    pack->dumped_n++;
    return 1;
}

/* OLD tp_dump: <key>_<w>x<h>_<fmt>_m<levels>.png (A8R8G8B8 level 0 as RGBA) or .dds (DXT, every
 * level uploaded), once per key, with a manifest.tsv line. */
static void r1_ce_tp_dump(r1_ce_pack *pack, uint64_t key, u32 fmt, u32 w, u32 h, u32 levels,
                          u32 nm, u32 n0, const u8 *bytes, u32 span)
{
    if (!r1_ce_dumped_insert(pack, key)) return;
    const int bc = r1hd_is_dxt(fmt);
    char fn[R1_CE_PATH];
    int len = snprintf(fn, sizeof fn, "%s\\%016llx_%ux%u_%02x_m%u.%s", pack->dump_dir,
                       (unsigned long long)key, w, h, fmt & 0xFFu, nm, bc ? "dds" : "png");
    if (len < 0 || len >= R1_CE_PATH) return;
    if (pack->manifest) {
        const u32 f = r1hd_base(fmt);
        fprintf(pack->manifest, "%016llx\t%u\t%u\t%s\t%u\t%s\n", (unsigned long long)key, w, h,
                !bc ? "RGBA8" : f == R1HD_DXT1 ? "DXT1" : f == R1HD_DXT23 ? "DXT3" : "DXT5",
                nm, fn + strlen(pack->dump_dir) + 1);
        fflush(pack->manifest);
    }
    if (!_access(fn, 0)) return;
    if (!bc) {
        const rsx_texture_standin_ctx *ctx = rsx_draw_engine_standin_ctx();
        rsx_tex_layout tl;
        rsx_texture_layout_pitched(fmt, w, h, (levels > 1 || !ctx) ? 0 : ctx->pitch, &tl);
        if ((uint64_t)tl.row_bytes * tl.rows > span) return;
        uint8_t *px = (uint8_t *)malloc((size_t)w * h * 4);
        if (!px) return;
        rsx_texture_decode(px, w * 4, bytes, w, h, &tl, rsx_texture_argb_is_rgba());
        stbi_write_png(fn, (int)w, (int)h, 4, px, (int)w * 4);
        free(px);
    } else {
        FILE *fp = fopen(fn, "wb");
        if (!fp) return;
        uint32_t hdr[32];
        r1hd_dds_header(hdr, w, h, fmt, nm);
        fwrite(hdr, 1, sizeof hdr, fp);
        const u32 row = r1hd_level_row(fmt, w), rows = r1hd_level_rows(fmt, h), stride = n0 / rows;
        for (u32 y = 0; y < rows; ++y) fwrite(bytes + (size_t)y * stride, 1, row, fp);
        size_t o = r1hd_level_size(fmt, w, h);
        u32 lw = w, lh = h;
        for (u32 l = 1; l < nm; ++l) {
            lw = lw > 1 ? lw >> 1 : 1; lh = lh > 1 ? lh >> 1 : 1;
            const size_t sz = r1hd_level_size(fmt, lw, lh);
            fwrite(bytes + o, 1, sz, fp);
            o += sz;
        }
        fclose(fp);
    }
    if (pack->dumped_n <= 4 || (pack->dumped_n % 500) == 0)
        fprintf(stderr, "[texpack] %u textures dumped to %s\n", pack->dumped_n, pack->dump_dir);
}

static int r1_ce_pack_lookup(void *user, u32 fmt, u32 w, u32 h, u32 levels,
                             const u8 *bytes, u32 span, rsx_texture_standin *out)
{
    r1_ce_pack *pack = (r1_ce_pack *)user;
    /* OLD tp_upload: RGBA8 / BC1-3 at least 4x4 (the HD packs also need 8x8, see r1hd_ineligible). */
    if (!pack || !bytes || !out || fmt > 255 || !levels || levels > R1HD_MAX_LEVELS ||
        !r1hd_handled_format(fmt) || w < 4 || h < 4 || w > 4096 || h > 4096) return 0;
    const int hd_ok = !r1hd_ineligible(fmt, w, h, 0, rsx_texture_argb_is_rgba());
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
    for (; lo < pack->count && pack->entries[lo].key == key; ++lo) {
        r1_ce_pack_entry *e = pack->entries + lo;
        if (e->kind == R1_CE_KIND_HD ? hd_ok && r1_ce_pack_load(pack, e, fmt, w, h, nm, out)
                                     : r1_ce_tp_load(pack, e, fmt, w, h, nm, bytes, out))
            return 1;
    }
    if (pack->dump) r1_ce_tp_dump(pack, key, fmt, w, h, levels, nm, (u32)n0, bytes, span);
    return 0;
}

static void r1_ce_tp_dump_open(r1_ce_pack *pack)
{
    char mp[R1_CE_PATH];
    _mkdir(pack->dump_dir);
    int len = snprintf(mp, sizeof mp, "%s\\manifest.tsv", pack->dump_dir);
    if (len < 0 || len >= R1_CE_PATH) return;
    FILE *in = fopen(mp, "r");
    const int had = in != NULL;
    if (in) {
        char line[512];
        uint64_t hv;
        while (fgets(line, sizeof line, in))
            if (strlen(line) > 16 && r1hd_key_of_name(line, &hv) && line[16] == '\t')
                r1_ce_dumped_insert(pack, hv);
        fclose(in);
    }
    pack->manifest = fopen(mp, "a");
    if (pack->manifest && !had)
        fprintf(pack->manifest, "# key\twidth\theight\tformat\tmips\tfile\n"
                "# key = 64-bit content hash of all mip levels + width/height/format/mips; stable across runs\n");
    fprintf(stderr, "[texpack] dumping textures to %s\n", pack->dump_dir);
}

/* Call once before FIFO startup. CE has no getter: only the title's slot
 * owner can affirm it is unused. Disabled/empty packs never touch the slot. */
static int r1_ce_texpack_install(int slot_free)
{
    static r1_ce_pack pack;
    if (!slot_free || pack.entries) return 0;
    const char *ui = getenv("RSX_HD_UI"), *world = getenv("RSX_TEXTURES_HD");
    char dir[R1_CE_PATH], tp_dir[R1_CE_PATH];
    int have_ui = ui && strlen(ui) < sizeof dir && r1hd_env_dir(ui, dir, sizeof dir);
    int have_world = world && *world && strcmp(world, "0") && _stricmp(world, "off");
    /* V15: OLD's RSX_TEXPACK (same-size replacements) and RSX_TEXDUMP, both opt-in. */
    const int have_tp = r1_ce_tp_env_dir("RSX_TEXPACK", "mods\\textures", tp_dir, sizeof tp_dir);
    const int have_dump = r1_ce_tp_env_dir("RSX_TEXDUMP", "texdump", pack.dump_dir, sizeof pack.dump_dir);
    if (!have_ui && !have_world && !have_tp && !have_dump) return 0;
    pack.entries = (r1_ce_pack_entry *)calloc(R1_CE_PACK_LIMIT, sizeof *pack.entries);
    if (!pack.entries) return 0;
    if (have_ui) r1_ce_pack_scan(&pack, dir);
    if (have_world) r1_ce_pack_scan(&pack, !strcmp(world, "1") || !_stricmp(world, "on")
                                    ? "textures_hd\\world" : world);
    const unsigned hd_count = pack.count;
    if (have_tp) {
        r1_ce_tp_scan(&pack, tp_dir, 0);
        fprintf(stderr, "[texpack] %u replacement textures in %s\n", pack.count - hd_count, tp_dir);
    }
    if (!pack.count && !have_dump) {
        free(pack.entries);
        pack.entries = NULL;
        return 0;
    }
    qsort(pack.entries, pack.count, sizeof *pack.entries, r1_ce_pack_compare);
    pack.remaining = r1hd_cache_budget(getenv("RSX_HD_UI_CACHE_MB"));
    if (hd_count) fprintf(stderr, "[r1 hd] indexed %u replacement textures\n", hd_count);
    if (have_dump) {
        pack.dump = 1;
        r1_ce_tp_dump_open(&pack);
    }
    rsx_draw_engine_set_texture_standin(r1_ce_pack_lookup, &pack);
    return 1;
}
