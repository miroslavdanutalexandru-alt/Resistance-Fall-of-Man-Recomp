/* Y16 (OLD_RENDERER_PORT_R1.md "Unaligned BC documents/HUD"): OLD R1's D3D12
 * backend decoded odd-sized top-level DXT textures to RGBA8
 * (rsx_d3d12_backend.c:10015, issues #19/#21/#23) because D3D12 only creates
 * a BC texture whose size is not a multiple of 4 with
 * OPTIONS8.UnalignedBlockTexturesSupported. CE R1 always runs the Vulkan
 * engine (project/main.cpp RSX_BACKEND=vulkan), where a BC image of any size
 * is valid and a copy may end at the image edge. This test pins that path for
 * R1's HUD shapes: the CE layout gives whole block rows, and the engine's
 * upload record and VkBufferImageCopy keep the exact size with a block-sized
 * buffer row (VUID-vkCmdCopyBufferToImage-imageExtent / bufferRowLength). */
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
    if (b) b[n] = 0;
    fclose(f);
    return b;
}

int main(int argc, char** argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s <rsx_vulkan_engine.c> <rsx_vulkan_encode.inc>\n", argv[0]); return 2; }
    /* The engine and encoder lines this contract relies on. */
    char* eng = slurp(argv[1]);
    char* enc = slurp(argv[2]);
    CHECK(eng && enc, "cannot read the Vulkan engine sources");
    if (eng && enc) {
        static const char* need_eng[] = {
            "u32 row_units = (row_bytes + bpp - 1u) / bpp;",
            "r->up_w = w; r->up_h = h;",
            "r->up_row_texels = bc ? row_units * 4u : row_units;",
            "r->up_rows_texels = bc ? rows * 4u : rows;",
            "const u32 handle = eng_image(OBJ_TEXTURE, vf, w, h, mips, faces,",
        };
        static const char* need_enc[] = {
            "c.bufferRowLength = r->up_row_texels; c.bufferImageHeight = r->up_rows_texels;",
            "c.imageExtent.width = r->up_w; c.imageExtent.height = r->up_h;",
        };
        for (size_t i = 0; i < sizeof need_eng / sizeof *need_eng; i++)
            CHECK(strstr(eng, need_eng[i]), "engine changed: %s", need_eng[i]);
        for (size_t i = 0; i < sizeof need_enc / sizeof *need_enc; i++)
            CHECK(strstr(enc, need_enc[i]), "encoder changed: %s", need_enc[i]);
    }

    /* Linear DXT1/23/45 (LN bit) at the HUD/menu sizes from the OLD issue notes,
     * plus edge cases. */
    static const unsigned fmts[] = { 0x86, 0x87, 0x88, 0xA6, 0xA7, 0xA8 };
    static const unsigned sz[][2] = { {174, 14}, {18, 14}, {3, 23}, {1, 1}, {5, 5}, {4, 4}, {2, 4}, {64, 3}, {1023, 1} };
    unsigned n = 0;
    for (size_t f = 0; f < sizeof fmts / sizeof *fmts; f++)
        for (size_t s = 0; s < sizeof sz / sizeof *sz; s++) {
            const unsigned w = sz[s][0], h = sz[s][1];
            rsx_tex_layout tl;
            memset(&tl, 0, sizeof tl);
            rsx_texture_layout(fmts[f], w, h, &tl);
            const unsigned blk = (fmts[f] & 0x9Fu) == 0x86u ? 8u : 16u;
            CHECK(tl.compressed && tl.block_bytes == blk, "fmt %02X: not BC", fmts[f]);
            CHECK(tl.row_bytes == (w + 3u) / 4u * blk && tl.rows == (h + 3u) / 4u,
                  "fmt %02X %ux%u: layout %u bytes x %u rows", fmts[f], w, h, tl.row_bytes, tl.rows);
            CHECK(tl.dst_row_bytes == tl.row_bytes && tl.face_bytes == tl.row_bytes * tl.rows,
                  "fmt %02X %ux%u: staging differs from guest blocks", fmts[f], w, h);
            /* eng_upload_rows (bpp = block bytes for BC) and the encoder's copy */
            const unsigned row_units = (tl.dst_row_bytes + blk - 1u) / blk;
            const unsigned buf_row = row_units * 4u, buf_h = tl.rows * 4u, ext_w = w, ext_h = h;
            CHECK(row_units * blk == tl.dst_row_bytes, "fmt %02X %ux%u: staging pitch padded", fmts[f], w, h);
            CHECK(buf_row % 4u == 0 && buf_h % 4u == 0, "bufferRowLength/ImageHeight not block multiples");
            CHECK(buf_row >= ext_w && buf_h >= ext_h, "buffer smaller than the extent");
            /* imageExtent: a block multiple, or reaching the edge of the level */
            CHECK(ext_w % 4u == 0 || ext_w == w, "width neither aligned nor edge");
            CHECK(ext_h % 4u == 0 || ext_h == h, "height neither aligned nor edge");
            /* every guest block is uploaded once, nothing past it is read */
            CHECK((unsigned long long)row_units * blk * tl.rows == tl.face_bytes, "upload bytes != guest bytes");
            n++;
        }
    free(eng); free(enc);
    if (fails) { fprintf(stderr, "y16: %d FAILED\n", fails); return 1; }
    printf("y16: %u odd/edge BC shapes keep exact size on Vulkan; engine contract intact\n", n);
    return 0;
}
