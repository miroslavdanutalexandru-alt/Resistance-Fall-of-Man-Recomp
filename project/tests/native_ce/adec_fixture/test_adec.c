#include "cellAdec.h"
#include "ffmpeg_runtime.h"
#include "ppu_context.h"
#include "ppu_memory.h"
#include "ps3emu/guest_call.h"
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static u8 arena[0x600000];
u8 *vm_base = arena;
u32 ppu_hle_inject_base = 0x100000;
PPU_THREAD_LOCAL ppu_context *g_active_ctx;
u32 g_ww_lo, g_ww_hi;
int g_resv_store_active, g_spu_coh_armed;
int spu_coh_is_reserved(u32 addr) { return 0; }
void spu_lockline_lock(void) { abort(); }
void spu_lockline_unlock(void) { abort(); }
void spu_coh_notify_write(u32 addr) { abort(); }
void ppu_resv_break_store(uint64_t ea) { abort(); }
void ps3_ww_report_inline(u32 addr, uint64_t val, int width) { abort(); }

enum { TYPE = 32, CB = 40, HANDLE = 56, PARAM = 64, AU = 128, DATA = 160, ITEM = 192, OUT = 256 };
static int events, packets, enabled;
static void callback(u32 opd, u64 h, u64 msg, u64 data, u64 arg, u64 e, u64 f, u64 g, u64 i)
{
    assert(opd == 123 && h == 0 && arg == 456);
    if (events++ == 0) {
        assert(msg == CELL_ADEC_MSG_TYPE_AUDONE && data == AU);
        // The demuxer can immediately reuse both buffers.
        memset(arena + AU, 0, 24);
        arena[DATA] = 0;
    } else {
        assert(msg == CELL_ADEC_MSG_TYPE_PCMOUT && data == 0);
    }
}
ps3_guest_caller_fn g_ps3_guest_caller = callback;

#ifdef PS3RECOMP_FFMPEG_RUNTIME
static const AVCodec *find_codec(enum AVCodecID id)
{
    static AVCodec codec;
    assert(enabled && id == AV_CODEC_ID_AC3);
    return &codec;
}
static AVCodecContext *context(const AVCodec *c) { return calloc(1, sizeof(AVCodecContext)); }
static AVPacket *packet(void) { return calloc(1, sizeof(AVPacket)); }
static AVFrame *frame(void) { return calloc(1, sizeof(AVFrame)); }
static void free_context(AVCodecContext **c) { free(*c); *c = NULL; }
static void free_packet(AVPacket **p) { assert(!(*p)->data); free(*p); *p = NULL; }
static void free_frame(AVFrame **f) { free(*f); *f = NULL; }
static int open_codec(AVCodecContext *c, const AVCodec *codec, AVDictionary **opts)
{
    assert(c->thread_count == 1);
    return 0;
}
static int send_packet(AVCodecContext *c, const AVPacket *p)
{
    assert(events == 1 && p->size == 1 && p->data[0] == 0x77);
    for (int i = 1; i <= AV_INPUT_BUFFER_PADDING_SIZE; ++i) assert(!p->data[i]);
    ++packets;
    return 0;
}
static int receive(AVCodecContext *c, AVFrame *f)
{
    // FFmpeg native order: FL, FR, FC, LFE, SL, SR.
    static float samples[6][1536] = {{.5f}, {-.5f}, {.25f}, {3.f}, {-.25f}, {.125f}};
    static u8 *planes[6];
    for (int i = 0; i < 6; ++i) planes[i] = (u8 *)samples[i];
    f->extended_data = planes;
    f->format = AV_SAMPLE_FMT_FLTP;
    f->nb_samples = 1536;
    f->ch_layout.order = AV_CHANNEL_ORDER_NATIVE;
    f->ch_layout.nb_channels = 6;
    f->ch_layout.u.mask = AV_CH_LAYOUT_5POINT1;
    return 0;
}
static void flush(AVCodecContext *c) {}
static void unref(AVFrame *f) {}
const PS3FFmpeg *ps3_ffmpeg_get(void)
{
    static const PS3FFmpeg ff = {
        .avcodec_find_decoder = find_codec, .avcodec_alloc_context3 = context,
        .avcodec_open2 = open_codec, .avcodec_free_context = free_context,
        .avcodec_send_packet = send_packet, .avcodec_receive_frame = receive,
        .avcodec_flush_buffers = flush, .av_packet_alloc = packet, .av_packet_free = free_packet,
        .av_frame_alloc = frame, .av_frame_free = free_frame, .av_frame_unref = unref
    };
    return &ff;
}
#endif

static void exercise(u32 codec, int mode, int lfe, int fp, u32 bytes)
{
    static const int map[] = {2, 0, 1, 4, 3, 5};
    vm_write32(TYPE, codec);
    vm_write32(CB, 123);
    vm_write32(CB + 4, 456);
    assert(!cellAdecOpen((void *)TYPE, NULL, (void *)CB, (void *)HANDLE));
    assert(vm_read32(HANDLE) == 0);
    arena[PARAM] = fp;
    arena[PARAM + 1] = mode;
    arena[PARAM + 2] = lfe;
    vm_write32(PARAM + 0x14, 0x3f000000); // scale 0.5
    for (int i = 0; i < 6; ++i) vm_write32(PARAM + 0x18 + 4*i, map[i]);
    assert(!cellAdecStartSeq(0, (void *)PARAM));
    vm_write32(AU, DATA);
    vm_write32(AU + 4, 1);
    vm_write64(AU + 8, 0x123456789abcdef0ULL);
    vm_write64(AU + 16, 0x6789abcdef012345ULL);
    arena[DATA] = 0x77;
    events = packets = 0;
    assert(!cellAdecDecodeAu(0, (void *)AU));
    assert(events == 2 && packets == (enabled && codec == 2));
    assert(!cellAdecGetPcmItem(0, (void *)ITEM));
    u32 it = vm_read32(ITEM), bsi = vm_read32(it + 16);
    assert(it == 0x140000 && bsi == it + 0x40);
    assert(vm_read32(it + 8) == (codec == 2 ? 0x500000 : it + 0x100));
    assert(vm_read32(it + 12) == bytes && vm_read32(bsi + 20) == bytes);
    assert(vm_read32(bsi) == codec && vm_read32(it + 24) == DATA && vm_read32(it + 28) == 1);
    assert(vm_read64(it + 32) == 0x123456789abcdef0ULL && vm_read64(it + 40) == 0x6789abcdef012345ULL);
    memset(arena + OUT, 0xcc, bytes + 1);
    assert(!cellAdecGetPcm(0, (void *)OUT) && arena[OUT + bytes] == 0xcc);
    assert(cellAdecGetPcm(0, NULL) == (s32)CELL_ADEC_ERROR_EMPTY);
    if (!enabled || codec != 2) {
        for (u32 i = 0; i < bytes; ++i) assert(!arena[OUT+i]);
    } else if (mode == 7 && fp && lfe) {
        const u32 expected[] = {0xbe800000, 0x3e800000, 0x3e000000, 0x3d800000, 0xbe000000, 0x3f800000};
        for (int i = 0; i < 6; ++i) assert(vm_read32(OUT + i*4) == expected[i]);
    } else if (mode == 2 && !lfe && !fp) {
        assert((s16)vm_read16(OUT) == (s16)((-.5f + .375f*.7071f)*.7f*.5f*32767.f));
        assert(vm_read16(OUT+2) == (u16)(.5f*.7f*.5f*32767.f));
    }
    assert(!cellAdecClose(0));
}

int main(int argc, char **argv)
{
#ifdef PS3RECOMP_FFMPEG_RUNTIME
    enabled = argc == 1;
#endif
    static const int channels[] = {2, 1, 2, 3, 3, 4, 4, 5};
    for (int m = 0; m < 8; ++m)
        for (int l = 0; l <= 1; ++l)
            for (int fp = 0; fp <= 1; ++fp)
                exercise(2, m, l, fp, 1536 * (channels[m] + l) * (fp ? 4 : 2));
    exercise(5, 0, 0, 0, 8192);
    return 0;
}
