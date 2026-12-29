#include "cellVdec.h"
#include "vdec_ffmpeg.h"
#include "../guest_struct.h"
#include "ps3emu/guest_call.h"
#include <stdio.h>
#include <stdlib.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); exit(1); } } while (0)
#define EA(x) ((void *)(uintptr_t)(x))
enum { TYPE = 0x10000, CB = 0x10010, HANDLE_OUT = 0x10020, AU = 0x10040,
       FMT = 0x10080, ITEM = 0x100a0, BUF = 0x20000 };
uint8_t *vm_base;
uint32_t ppu_vm_size = 32u << 20, ppu_hle_inject_base = 0x01000000;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) {}
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) {}
int spu_coh_is_reserved(uint32_t a) { return 0; }
void spu_coh_notify_write(uint32_t a) {}
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
volatile long g_ps3_host_pause_gen;
volatile int g_ps3_host_paused;
static unsigned long long now = 100;
unsigned long long ps3_ms_now(void) { return now; }
unsigned long long cellVdec_endseq_pending_ms(void);
int cellVdec_movie_active(unsigned);
double cellVdec_movie_tex_wait(unsigned);
void cellVdec_movie_stats(unsigned *, unsigned *, unsigned *, unsigned *);

static HANDLE picture;
static unsigned done, pics, ended;
static void callback(u32 opd, u64 handle, u64 msg, u64 data, u64 arg, u64 a, u64 b, u64 c, u64 d)
{
    CHECK(opd == 0x1234 && !handle && !data && arg == 0xdeadbeef);
    if (msg == CELL_VDEC_MSG_TYPE_AUDONE) done++;
    else if (msg == CELL_VDEC_MSG_TYPE_PICOUT) {
        CHECK(++pics == done && !g_ps3_host_paused);
        CHECK(cellVdecGetPicItem(0, EA(ITEM)) == CELL_OK);
        SetEvent(picture);
    } else {
        CHECK(msg == CELL_VDEC_MSG_TYPE_SEQDONE && pics == done);
        ended++;
    }
}
ps3_guest_caller_fn g_ps3_guest_caller = callback;

/* Replace only libavcodec: hold the third frame until CE drains it. */
struct VdecFf { u32 held; };
static VdecFf decoder;
VdecFf *vdec_ff_open(u32 codec) { return &decoder; }
void vdec_ff_close(VdecFf *d) {}
void vdec_ff_reset(VdecFf *d) { d->held = 0; }
static void frame(u32 token, vdec_ff_emit_fn emit, void *ctx)
{
    VdecFfPicture pic = { calloc(6, 1), 2, 2, token, 1, 1, 3000 };
    emit(ctx, &pic);
}
int vdec_ff_decode(VdecFf *d, const u8 *au, u32 size, u32 token, vdec_ff_emit_fn emit, void *ctx)
{
    if (token == 3) d->held = token;
    else frame(token, emit, ctx);
    return 0;
}
void vdec_ff_drain(VdecFf *d, vdec_ff_emit_fn emit, void *ctx)
{
    if (d->held) frame(d->held, emit, ctx);
    d->held = 0;
}
void vdec_store_picture(u32 dst, const u8 *yuv, u32 w, u32 h, u32 fmt, u32 matrix, u8 alpha)
{
    CHECK(w == 2 && h == 2);
    vm_write8(dst, alpha);
}

int main(void)
{
    vm_base = calloc(1, ppu_vm_size);
    picture = CreateEvent(NULL, FALSE, FALSE, NULL);
    CHECK(vm_base && picture);
    vm_write32(TYPE, CELL_VDEC_CODEC_TYPE_AVC);
    vm_write32(CB, 0x1234);
    vm_write32(CB + 4, 0xdeadbeef);
    vm_write32(HANDLE_OUT, ~0u);
    CHECK(cellVdecOpen(EA(TYPE), NULL, EA(CB), EA(HANDLE_OUT)) == CELL_OK);
    CHECK(vm_read32(HANDLE_OUT) == 0 && cellVdecStartSeq(0) == CELL_OK);
    vm_write32(AU, 0x40000);
    vm_write32(AU + 4, 1);
    vm_write64(AU + 8, 0xffffffffu);
    vm_write64(AU + 16, 0xffffffffu);
    vm_write64(AU + 24, 0x123456789abcdef0ull);
    vm_write8(FMT + 8, 42);
    for (unsigned i = 0; i < 3; i++) {
        if (i == 2) { g_ps3_host_paused = 1; InterlockedIncrement(&g_ps3_host_pause_gen); }
        CHECK(cellVdecDecodeAu(0, 0, EA(AU)) == CELL_OK);
        CHECK(cellVdec_movie_active(250));
        if (i == 2) {
            CHECK(WaitForSingleObject(picture, 350) == WAIT_TIMEOUT);
            now += 5000;
            InterlockedIncrement(&g_ps3_host_pause_gen);
            g_ps3_host_paused = 0;
            CHECK(WaitForSingleObject(picture, 60) == WAIT_TIMEOUT);
        }
        CHECK(WaitForSingleObject(picture, 2000) == WAIT_OBJECT_0);
        u32 item = vm_read32(ITEM);
        CHECK(item == ppu_hle_inject_base + 0x50000);
        CHECK(vm_read64(item + 16) == i * 3000 && vm_read64(item + 32) == i * 3000);
        CHECK(vm_read64(item + 48) == 0x123456789abcdef0ull);
        CHECK(cellVdecGetPicture(0, EA(FMT), i == 2 ? NULL : EA(BUF + i * 16)) == CELL_OK);
        if (i < 2) CHECK(vm_read8(BUF + i * 16) == 42);
    }
    CHECK(cellVdecDecodeAu(0, 0, EA(AU)) == CELL_OK);
    CHECK(cellVdec_movie_tex_wait(BUF + 16) == 0);
    CHECK(cellVdec_movie_tex_wait(BUF) > 0);
    unsigned taken, skipped, dec, out;
    cellVdec_movie_stats(&taken, &skipped, &dec, &out);
    CHECK(taken == 2 && skipped == 1);
    CHECK(cellVdecEndSeq(0) == CELL_OK && ended == 1 && cellVdec_endseq_pending_ms() == now);
    CHECK(cellVdecStartSeq(0) == CELL_OK && !cellVdec_endseq_pending_ms());
    CHECK(cellVdec_movie_tex_wait(BUF) == 0);
    CHECK(cellVdecClose(0) == CELL_OK);
    CloseHandle(picture);
    free(vm_base);
    return 0;
}
