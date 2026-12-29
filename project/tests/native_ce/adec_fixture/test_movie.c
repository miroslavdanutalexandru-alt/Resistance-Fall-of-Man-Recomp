#include "adec_guest.h"
#include "cellVdec.h"
#include "vdec_ffmpeg.h"
#include <stdio.h>

static unsigned pictures, audio, audible;

static void picture(void *ctx, const VdecFfPicture *pic)
{
    assert(pic->width == 1280 && pic->height == 720 && pic->yuv);
    ++pictures;
    free(pic->yuv);
}

static void decode_audio(const u8 *data, u32 size)
{
    assert(size <= 4096);
    memcpy(arena + DATA, data, size);
    vm_write32(AU, DATA);
    vm_write32(AU + 4, size);
    events = 0;
    assert(!cellAdecDecodeAu(0, (void *)AU) && events == 2);
    assert(!cellAdecGetPcmItem(0, (void *)ITEM));
    const u32 bytes = vm_read32(vm_read32(ITEM) + 12);
    assert(bytes == 1536 * 6 * 2);
    memset(arena + OUT, 0, bytes);
    assert(!cellAdecGetPcm(0, (void *)OUT));
    ++audio;
    for (u32 i = 0; i < bytes; i += 2) {
        if (abs((s16)vm_read16(OUT + i)) > 32) {
            ++audible;
            break;
        }
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    VdecFf *video = vdec_ff_open(CELL_VDEC_CODEC_TYPE_AVC);
    assert(video);
    vm_write32(TYPE, CELL_ADEC_TYPE_AC3);
    vm_write32(CB, 123);
    vm_write32(CB + 4, 456);
    assert(!cellAdecOpen((void *)TYPE, NULL, (void *)CB, (void *)HANDLE));
    arena[PARAM + 1] = 7;
    arena[PARAM + 2] = 1;
    vm_write32(PARAM + 0x14, 0x3f800000);
    for (int i = 0; i < 6; ++i) vm_write32(PARAM + 0x18 + 4*i, i);
    assert(!cellAdecStartSeq(0, (void *)PARAM));

    // The NTSC intro has a sector-aligned movi list with one AU per chunk.
    static u8 packet[1024 * 1024];
    assert(fread(packet, 1, 2048, file) == 2048 && !memcmp(packet + 2044, "movi", 4));
    unsigned frames = 0;
    for (unsigned i = 0; i < 4096 && frames < 240; ++i) {
        char id[4];
        u32 size;
        assert(fread(id, 1, 4, file) == 4 && fread(&size, 4, 1, file) == 1);
        assert(size <= sizeof packet && fread(packet, 1, size, file) == size);
        if (size & 1) assert(fgetc(file) != EOF);
        if (!size) continue;
        if (!memcmp(id, "00dc", 4))
            assert(!vdec_ff_decode(video, packet, size, ++frames, picture, NULL));
        else if (!memcmp(id, "01wb", 4))
            decode_audio(packet, size);
    }
    vdec_ff_drain(video, picture, NULL);
    vdec_ff_close(video);
    assert(!cellAdecClose(0));
    fclose(file);
    printf("720p pictures=%u, 5.1 PCM blocks=%u, above threshold=%u\n", pictures, audio, audible);
    assert(frames == 240 && pictures == frames && audio == 250 && audible > audio / 2);
    return 0;
}
