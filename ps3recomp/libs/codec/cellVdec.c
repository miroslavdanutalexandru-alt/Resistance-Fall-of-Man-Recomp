/*
 * ps3recomp - cellVdec HLE implementation
 *
 * H.264 and MPEG-2 decode through libavcodec when the runtime is built with
 * PS3RECOMP_FFMPEG_RUNTIME and the library is present (vdec_ffmpeg.c,
 * ffmpeg_runtime.c): every AU is decoded, pictures are queued in display
 * order and announced with PICOUT, and GetPicture converts them to the
 * requested format. Otherwise this is the callback-only decoder it always
 * was: AUDONE and PICOUT per AU, and a black picture.
 */

#include "cellVdec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>   /* SRWLOCK / CONDITION_VARIABLE: RFOM_MOVIE_TEX_WAIT */
#include "vdec_ffmpeg.h"
#include "../guest_struct.h"   /* GUEST_EA, vm_read/vm_write: guest EA -> host */
#include "ps3emu/guest_call.h" /* g_ps3_guest_caller -- cbFunc is a GUEST OPD */
#include "../../runtime/memory/vm.h"     /* VM_HLE_INJECT_BASE */

/* ---------------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/
#define MAX_VDEC 4
#define VDEC_QUEUE   32   /* decoded pictures waiting for GetPicture */
#define VDEC_BUSY_AT 16   /* refuse new AUs past this many (EndSeq can add more) */
#define VDEC_AU_RING 64   /* AUs remembered for pictures that come out late */

/* A decoded picture waiting for the title (decoder path only). */
typedef struct {
    u8* yuv;            /* I420, width x height */
    CellVdecPicItem item;
    int pictType;       /* 1 I, 2 P, 3 B, 0 unknown */
    int key;
    u32 frameTicks;     /* one frame, 90 kHz (0 unknown) */
} VdecPic;

typedef struct {
    int in_use;
    u32 codecType;
    u32 cbFunc;         /* guest EA of the callback's OPD */
    u32 cbArg;          /* guest EA handed back to it     */
    int seqStarted;
    CellVdecPicItem lastPic;
    int hasPic;
    u32 auCount;        /* total AUs decoded */
    u16 width;          /* configured resolution (0 = use default) */
    u16 height;
    /* Decoder path: NULL when there is no libavcodec, and then nothing
     * below is used. */
    VdecFf* ff;
    VdecPic queue[VDEC_QUEUE];
    u32 qHead, qCount;
    CellVdecAuInfo aus[VDEC_AU_RING];   /* by auCount % VDEC_AU_RING */
    u32 newPics;        /* pictures queued by the current decode call */
    u64 nextPts;        /* synthesized PTS for an AU that carries none (90 kHz) */
} VdecSlot;

static VdecSlot s_vdec[MAX_VDEC];

/* v126: when the last EndSeq not followed by a StartSeq/Close/Open happened
 * (ms clock), for the port's movie-end watchdog: a movie that reached its end
 * and never let the title go on dumps every thread once. 0 = none pending. */
extern unsigned long long ps3_ms_now(void);
static volatile unsigned long long s_vdec_endseq_ms = 0;
unsigned long long cellVdec_endseq_pending_ms(void) { return s_vdec_endseq_ms; }

/* Resistance port: ms clock of the last DecodeAu. The present path uses it to
 * tell a playing movie apart from other flip-mode-2 time (boot, loading). */
static volatile unsigned long long s_vdec_last_au_ms = 0;
int cellVdec_movie_active(unsigned window_ms);
/* Movie-stall evidence for run.log: the last AU of the running sequence per
 * decoder (0 = none since StartSeq) and the start of a run of BUSY refusals. */
static unsigned long long s_vdec_seq_au_ms[MAX_VDEC];
static unsigned long long s_vdec_busy_since[MAX_VDEC];
static unsigned s_vdec_busy_logged[MAX_VDEC];
/* sys_ppu_thread.c: bumped on every host pause and resume (focus loss, F10
 * menu, quit prompt). A gap that spans a pause is the pause, not a stall. */
extern volatile long g_ps3_host_pause_gen;
static long s_vdec_seq_gen[MAX_VDEC], s_vdec_busy_gen[MAX_VDEC];
#define VDEC_STALL_MS 1500u
/* 1 = log "movie stall": a gap over VDEC_STALL_MS between two AUs of one
 * sequence (prev_ms 0 = first AU since StartSeq) with no host pause in it. */
static int vdec_is_stall(unsigned long long prev_ms, unsigned long long now_ms, long gen_prev, long gen_now)
{
    return prev_ms != 0 && now_ms - prev_ms > VDEC_STALL_MS && gen_prev == gen_now;
}
int cellVdec_movie_active(unsigned window_ms)
{
    const unsigned long long t = s_vdec_last_au_ms;
    return t != 0 && ps3_ms_now() - t < (unsigned long long)window_ms;
}

/* Resistance port: movie evidence for the backend's per-5 s "movie LFC" line (rsx_d3d12_backend.c):
 * pictures the title took (GetPicture with a buffer) or skipped (GetPicture without one: the player
 * dropping a late picture), and the slowest AU decode / picture copy-out. Read and reset there; a
 * count lost to the race between the two threads only blurs a diagnostic. */
static volatile unsigned s_vdec_st_taken, s_vdec_st_skipped, s_vdec_st_dec_us, s_vdec_st_out_us;
static unsigned long long vdec_us_now(void)
{
    struct timespec ts;
    if (!timespec_get(&ts, TIME_UTC)) return 0;
    return (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)ts.tv_nsec / 1000ull;
}
static void vdec_st_max(volatile unsigned* m, unsigned long long t0)
{
    const unsigned long long t1 = vdec_us_now();
    if (!t0 || t1 < t0 || t1 - t0 > 10000000ull) return;
    if ((unsigned)(t1 - t0) > *m) *m = (unsigned)(t1 - t0);
}
void cellVdec_movie_stats(unsigned* taken, unsigned* skipped, unsigned* dec_max_us, unsigned* out_max_us)
{
    *taken = s_vdec_st_taken; s_vdec_st_taken = 0;
    *skipped = s_vdec_st_skipped; s_vdec_st_skipped = 0;
    *dec_max_us = s_vdec_st_dec_us; s_vdec_st_dec_us = 0;
    *out_max_us = s_vdec_st_out_us; s_vdec_st_out_us = 0;
}
/* RFOM_MOVIE_TRACE=1 (diagnostic): "[mtr]" lines for every picture the title takes and every movie
 * present (rsx_d3d12_backend.c), on one microsecond clock -- shows pictures taken in bursts or skipped
 * against the presents. */
static volatile unsigned s_vdec_tr_seq, s_vdec_tr_dst;
static volatile unsigned long long s_vdec_tr_pts;
int cellVdec_movie_trace(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_MOVIE_TRACE"); on = (e && *e && atoi(e) != 0); }
    return on;
}
void cellVdec_trace_present(const char* what)
{
    fprintf(stderr, "[mtr] %s t=%llu seq=%u pts=%llu dst=0x%08X%c", what, vdec_us_now(), s_vdec_tr_seq,
            s_vdec_tr_pts, s_vdec_tr_dst, 10);
}
/* the last pictures' buffers and the picture now held in each, for cellVdec_trace_tex */
static volatile unsigned s_vdec_tr_buf[8], s_vdec_tr_bufseq[8];
static volatile unsigned s_last_drawn;   /* newest picture a movie draw has read (cellVdec_movie_tex_wait) */
static SRWLOCK s_vdec_tw_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_vdec_tw_cv = CONDITION_VARIABLE_INIT;
static void vdec_tr_note(unsigned dst, unsigned seq)
{
    AcquireSRWLockExclusive(&s_vdec_tw_lock);
    int i, done = 0;
    for (i = 0; i < 8 && !done; i++) if (s_vdec_tr_buf[i] == dst) { s_vdec_tr_bufseq[i] = seq; done = 1; }
    for (i = 0; i < 8 && !done; i++) if (!s_vdec_tr_buf[i]) { s_vdec_tr_buf[i] = dst; s_vdec_tr_bufseq[i] = seq; done = 1; }
    if (!done) { memset((void*)s_vdec_tr_buf, 0, sizeof s_vdec_tr_buf); s_vdec_tr_buf[0] = dst; s_vdec_tr_bufseq[0] = seq; }
    ReleaseSRWLockExclusive(&s_vdec_tw_lock);
    WakeAllConditionVariable(&s_vdec_tw_cv);
}
static void vdec_tr_reset(void)
{
    AcquireSRWLockExclusive(&s_vdec_tw_lock);
    memset((void*)s_vdec_tr_buf, 0, sizeof s_vdec_tr_buf);
    s_last_drawn = 0;
    ReleaseSRWLockExclusive(&s_vdec_tw_lock);
    WakeAllConditionVariable(&s_vdec_tw_cv);
}
/* RFOM_MOVIE_TEX_WAIT (default on, 0 = off): Resistance takes each movie picture into a ring of 3 buffers
 * on its player thread while the main thread draws the previous one; now and then the take slips a frame
 * and the main thread already draws the buffer it is about to fill. On a PS3 the RSX runs about a frame
 * behind the CPU, so the copy still lands first; the port's renderer reads at once and showed the picture
 * from 3 frames back (the movie jerked back 2 and on 4 frames). A movie draw that reads a picture buffer
 * holding a picture 2+ older than the newest one taken waits (at most 50 ms) for that buffer's copy.
 * Called from the renderer's texture upload (rsx_d3d12_backend.c); returns the ms waited. */
double cellVdec_movie_tex_wait(unsigned off)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RFOM_MOVIE_TEX_WAIT"); on = !(e && *e && atoi(e) == 0); }
    if (!on || !s_vdec_tr_buf[0] || !cellVdec_movie_active(250)) return 0.0;
    double waited = 0.0;
    AcquireSRWLockShared(&s_vdec_tw_lock);
    for (int i = 0; i < 8; i++) {
        if (s_vdec_tr_buf[i] != off) continue;
        const unsigned held = s_vdec_tr_bufseq[i];
        if (held >= s_last_drawn) { s_last_drawn = held; break; }   /* the same picture or a newer one: as intended */
        const unsigned long long t0 = vdec_us_now();
        for (;;) {
            const unsigned long long el = vdec_us_now() - t0;
            if (el >= 50000ull || s_vdec_tr_buf[i] != off || s_vdec_tr_bufseq[i] != held) break;
            SleepConditionVariableSRW(&s_vdec_tw_cv, &s_vdec_tw_lock, (DWORD)((50000ull - el) / 1000ull) + 1,
                                      CONDITION_VARIABLE_LOCKMODE_SHARED);
        }
        waited = (double)(vdec_us_now() - t0) / 1000.0;
        if (s_vdec_tr_buf[i] == off && s_vdec_tr_bufseq[i] > s_last_drawn) s_last_drawn = s_vdec_tr_bufseq[i];
        break;
    }
    ReleaseSRWLockShared(&s_vdec_tw_lock);
    if (waited > 0.0) {
        static unsigned n = 0;
        if (n < 16 || cellVdec_movie_trace()) { n++;
            fprintf(stderr, "[cellVdec] movie draw waited %.1f ms for its picture (buffer 0x%08X; RFOM_MOVIE_TEX_WAIT=0 = off)%c",
                    waited, off, 10); }
    }
    return waited;
}
/* RSX texture upload at guest offset off: which picture a movie draw reads (matched to a picture buffer) */
void cellVdec_trace_tex(unsigned off)
{
    for (int i = 0; i < 8; i++) {
        const unsigned b = s_vdec_tr_buf[i];
        if (b && (off == b || (off & 0x0FFFFFFFu) == (b & 0x0FFFFFFFu)))
        { fprintf(stderr, "[mtr] tex t=%llu off=0x%08X seq=%u%c", vdec_us_now(), off, s_vdec_tr_bufseq[i], 10); return; }
    }
    static unsigned seen[48]; static int n = 0;
    for (int i = 0; i < n; i++) if (seen[i] == off) return;
    if (n < 48) { seen[n++] = off; fprintf(stderr, "[mtr] tex-other off=0x%08X%c", off, 10); }
}

/* Deliver a vdec message to the guest callback (handle, msgType, msgData,
 * cbArg). It is a guest OPD, so it goes through g_ps3_guest_caller; this used
 * to call it as a host function pointer, which crashes the first time a
 * title's callback is reached.
 * ponytail: synchronous on the caller's thread, like adec_notify; give it a
 * decoder thread if a title's callback ever blocks on the DecodeAu caller. */
static void vdec_notify(CellVdecHandle handle, u32 msg_type, s32 msg_data)
{
    if (handle >= MAX_VDEC || !s_vdec[handle].in_use) return;
    const VdecSlot* v = &s_vdec[handle];
    if (!v->cbFunc || !g_ps3_guest_caller) return;
    g_ps3_guest_caller(v->cbFunc, (u64)handle, (u64)msg_type,
                       (u64)(s64)msg_data, (u64)v->cbArg, 0, 0, 0, 0);
}

/* ---------------------------------------------------------------------------
 * Decoder path (libavcodec present)
 * -----------------------------------------------------------------------*/

static void vdec_queue_clear(VdecSlot* v)
{
    for (u32 i = 0; i < v->qCount; i++)
        free(v->queue[(v->qHead + i) % VDEC_QUEUE].yuv);
    v->qHead = v->qCount = 0;
}

/* vdec_ff_emit_fn: queue a decoded picture under the item of the AU it was
 * decoded from. Pictures leave the decoder in display order, so with B-frames
 * that is not the AU just submitted; the token is that AU's auCount. */
static void vdec_on_picture(void* ctx, const VdecFfPicture* pic)
{
    VdecSlot* v = (VdecSlot*)ctx;
    if (v->qCount == VDEC_QUEUE) {
        printf("[cellVdec] picture queue full; dropping the oldest\n");
        free(v->queue[v->qHead].yuv);
        v->qHead = (v->qHead + 1) % VDEC_QUEUE;
        v->qCount--;
    }
    const CellVdecAuInfo* au = &v->aus[pic->token % VDEC_AU_RING];
    VdecPic* q = &v->queue[(v->qHead + v->qCount) % VDEC_QUEUE];
    memset(q, 0, sizeof(*q));
    q->yuv = pic->yuv;
    q->pictType = pic->pict_type;
    q->key = pic->key;
    q->frameTicks = pic->frame_ticks;
    q->item.codecType = v->codecType;
    q->item.startAddr = au->startAddr;
    q->item.size      = au->size;
    q->item.auNum     = pic->token;
    /* An AU without a time stamp (both words 0xFFFFFFFF, as GoW:A's demuxer
     * sends every one of them) gets the next one on the stream's clock; a
     * player that paces display by PTS otherwise never shows a second picture. */
    const u32 ticks = pic->frame_ticks ? pic->frame_ticks : 3003u;
    /* Resistance port (v192): Fall of Man's own movie demuxer sends every AU
     * with pts = {upper 0, lower 0xFFFFFFFF}: "no time stamp" in the low word
     * only (a PTS is 33 bits; the upper word just carries bit 32). That was
     * taken as a real PTS, so every picture of a movie had the SAME time stamp.
     * Suspected cause of the York intro movie jumping back a frame or two about
     * every 1.5 s (user): a player that orders its decoded pictures by time
     * stamp cannot tell them apart. A low word of
     * 0xFFFFFFFF is now invalid too and gets the next stamp on the stream's
     * clock. VDEC_PTS_SYNTH=0 = old. */
    static int s_synth = -1;
    if (s_synth < 0) { const char* e = getenv("VDEC_PTS_SYNTH"); s_synth = e ? atoi(e) : 1; }
    const int inval = au->pts == ~0ull || (s_synth && (u32)au->pts == 0xFFFFFFFFu);
    const u64 pts = inval ? v->nextPts : au->pts;
    v->nextPts = pts + ticks;
    q->item.pts       = pts;
    q->item.dts       = (au->dts == ~0ull || (s_synth && (u32)au->dts == 0xFFFFFFFFu)) ? pts : au->dts;
    q->item.userData  = au->userData;
    q->item.status    = 0;
    q->item.picFmt    = CELL_VDEC_PIC_FMT_YUV420P;
    q->item.width     = (u16)pic->width;
    q->item.height    = (u16)pic->height;
    v->qCount++;
    v->newPics++;
}

/* PICOUT for each picture the last decoder call queued. */
static void vdec_notify_new_pics(CellVdecHandle handle)
{
    u32 n = s_vdec[handle].newPics;
    s_vdec[handle].newPics = 0;
    while (n--)
        vdec_notify(handle, CELL_VDEC_MSG_TYPE_PICOUT, CELL_OK);
}

/* ---------------------------------------------------------------------------
 * API implementations
 * -----------------------------------------------------------------------*/

/* cellVdecQueryAttr: how much work memory the decoder wants, before Open.
 * CellVdecAttr (guest, big-endian): +0 u32 memSize, +4 u8 cmdDepth,
 * +8 u32 decoderVerUpper, +0xC u32 decoderVerLower.
 * Decoding is host-side, so the guest's buffer is never touched; memSize only
 * has to be something the title can allocate. cmdDepth sizes the title's own
 * AU queue, so it must not be 0. Unimplemented, the call left the struct
 * unfilled and a movie player (Resistance: Fall of Man) gave up and retried
 * forever. */
s32 cellVdecQueryAttr(const CellVdecType* type, void* attr)
{
    u32 ea = (u32)(uintptr_t)attr;
    if (!type || !ea)
        return (s32)CELL_VDEC_ERROR_ARG;
    vm_write32(ea + 0x0, 0x100000);   /* memSize: 1 MB */
    vm_write8 (ea + 0x4, 4);          /* cmdDepth */
    vm_write32(ea + 0x8, 0x00010000); /* decoderVerUpper */
    vm_write32(ea + 0xC, 0);          /* decoderVerLower */
    return CELL_OK;
}

/* cellVdecOpen(type, res, cb, handle) -- FOUR arguments, like cellAdecOpen.
 * cb is a guest pointer to { u32 cbFunc; u32 cbArg; }. Declared with five,
 * `handle` came from r7 instead of r6: the handle was written somewhere
 * random and the title's own handle stayed 0 (Resistance: Fall of Man opened
 * handle 1, then called StartSeq(0)); four Opens later every call was BUSY. */
s32 cellVdecOpen(const CellVdecType* type, const CellVdecResource* res,
                  const CellVdecCb* cb, CellVdecHandle* handle)
{
    (void)res;
    u32 cb_ea = (u32)(uintptr_t)cb;

    u32 codec_type = type ? vm_read32(GUEST_EA(type)) : 0;   /* codecType */
    printf("[cellVdec] Open(codecType=%u)\n", codec_type);

    if (!type || !handle)
        return (s32)CELL_VDEC_ERROR_ARG;

    for (int i = 0; i < MAX_VDEC; i++) {
        if (!s_vdec[i].in_use) {
            memset(&s_vdec[i], 0, sizeof(VdecSlot));
            s_vdec[i].in_use = 1;
            s_vdec[i].codecType = codec_type;
            s_vdec[i].cbFunc = cb_ea ? vm_read32(cb_ea + 0) : 0;
            s_vdec[i].cbArg  = cb_ea ? vm_read32(cb_ea + 4) : 0;
            s_vdec[i].ff = vdec_ff_open(codec_type);
            s_vdec_endseq_ms = 0;
            vm_write32((u32)(uintptr_t)handle, (u32)i);
            printf("[cellVdec] Open -> handle=%u\n", i);
            if (s_vdec[i].ff)
                printf("[cellVdec] decoding with libavcodec\n");
            return CELL_OK;
        }
    }
    return (s32)CELL_VDEC_ERROR_BUSY;
}

/* The Ex variants take CellVdecTypeEx { s32 codecType; codecSpecificInfo* } and
 * CellVdecResourceEx (SPURS instead of SPU-thread resources). Only the codec type
 * is read, and it is the first word of both type structs; the attr layout is the
 * same. God of War: Ascension's menu video player calls only these; with them
 * unregistered QueryAttrEx failed and the menu background video never started. */
s32 cellVdecQueryAttrEx(const CellVdecType* type, void* attr)
{
    return cellVdecQueryAttr(type, attr);
}

s32 cellVdecOpenEx(const CellVdecType* type, const CellVdecResource* res,
                   const CellVdecCb* cb, CellVdecHandle* handle)
{
    return cellVdecOpen(type, res, cb, handle);
}

s32 cellVdecClose(CellVdecHandle handle)
{
    printf("[cellVdec] Close(handle=%u)\n", handle);

    if (handle >= MAX_VDEC || !s_vdec[handle].in_use)
        return (s32)CELL_VDEC_ERROR_ARG;

    if (s_vdec[handle].ff) {
        vdec_queue_clear(&s_vdec[handle]);
        vdec_ff_close(s_vdec[handle].ff);
        s_vdec[handle].ff = NULL;
    }
    s_vdec[handle].in_use = 0;
    s_vdec_endseq_ms = 0;
    return CELL_OK;
}

s32 cellVdecStartSeq(CellVdecHandle handle)
{
    printf("[cellVdec] StartSeq(handle=%u)\n", handle);

    if (handle >= MAX_VDEC || !s_vdec[handle].in_use)
        return (s32)CELL_VDEC_ERROR_ARG;

    vdec_tr_reset();   /* a new movie: forget the last one's picture buffers */
    s_vdec[handle].seqStarted = 1;
    s_vdec_endseq_ms = 0;
    s_vdec_seq_au_ms[handle] = 0;
    s_vdec_seq_gen[handle] = g_ps3_host_pause_gen;
    s_vdec_busy_since[handle] = 0;
    if (s_vdec[handle].ff) {
        /* A new sequence: nothing from the last one is shown. */
        vdec_ff_reset(s_vdec[handle].ff);
        s_vdec[handle].nextPts = 0;
        vdec_queue_clear(&s_vdec[handle]);
    }
    return CELL_OK;
}

s32 cellVdecEndSeq(CellVdecHandle handle)
{
    printf("[cellVdec] EndSeq(handle=%u)\n", handle);

    if (handle >= MAX_VDEC || !s_vdec[handle].in_use)
        return (s32)CELL_VDEC_ERROR_ARG;

    s_vdec[handle].seqStarted = 0;

    /* Pictures the decoder still holds for reordering come out now, each
     * with its PICOUT, before SEQDONE. */
    if (s_vdec[handle].ff) {
        vdec_ff_drain(s_vdec[handle].ff, vdec_on_picture, &s_vdec[handle]);
        vdec_notify_new_pics(handle);
    }

    /* Notify sequence done */
    vdec_notify(handle, CELL_VDEC_MSG_TYPE_SEQDONE, CELL_OK);
    s_vdec_endseq_ms = ps3_ms_now();
    { VdecSlot* v = &s_vdec[handle];
      printf("[cellVdec] EndSeq done: %u AUs decoded, %u pictures still queued for the title%c",
             v->auCount, v->qCount, 10); }

    return CELL_OK;
}

s32 cellVdecDecodeAu(CellVdecHandle handle, s32 mode, const CellVdecAuInfo* auInfo)
{
    (void)mode;

    if (handle >= MAX_VDEC || !s_vdec[handle].in_use)
        return (s32)CELL_VDEC_ERROR_ARG;
    if (!auInfo)
        return (s32)CELL_VDEC_ERROR_ARG;

    VdecSlot* v = &s_vdec[handle];

    /* CellVdecAuInfo mixes u32 and u64, so it comes across field by field: a
     * big-endian u64 is high word first, and a word-at-a-time copy would put
     * the two halves the wrong way round on a little-endian host. */
    u32 au_ea = GUEST_EA(auInfo);
    CellVdecAuInfo au;
    au.startAddr = vm_read32(au_ea + (u32)offsetof(CellVdecAuInfo, startAddr));
    au.size      = vm_read32(au_ea + (u32)offsetof(CellVdecAuInfo, size));
    au.pts       = vm_read64(au_ea + (u32)offsetof(CellVdecAuInfo, pts));
    au.dts       = vm_read64(au_ea + (u32)offsetof(CellVdecAuInfo, dts));
    au.userData  = vm_read64(au_ea + (u32)offsetof(CellVdecAuInfo, userData));

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    /* Resistance port: one line per AU (30/s in movies) on the decode thread,
     * into an unbuffered run.log. Logs the first 8; VDEC_LOG=1 logs all. */
    { static int lg = -1; static unsigned n = 0;
      const unsigned long long now = ps3_ms_now();
      s_vdec_last_au_ms = now;
      /* a long gap between two AUs of one sequence = the movie stalled (and recovered) */
      const long gen = g_ps3_host_pause_gen;
      if (vdec_is_stall(s_vdec_seq_au_ms[handle], now, s_vdec_seq_gen[handle], gen))
          fprintf(stderr, "[cellVdec] movie stall: no AU for %llu ms (handle %u, %u pictures queued)\n",
                  now - s_vdec_seq_au_ms[handle], handle, v->qCount);
      s_vdec_seq_au_ms[handle] = now;
      s_vdec_seq_gen[handle] = gen;
      if (lg < 0) { const char* e = getenv("VDEC_LOG"); lg = e ? atoi(e) : 0; }
      if (lg || n < 8) { n++;
          printf("[cellVdec] DecodeAu(handle=%u, addr=0x%X, size=%u, pts=%llu)\n",
                 handle, au.startAddr, au.size,
                 (unsigned long long)au.pts); } }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

    if (v->ff) {
        if (v->qCount >= VDEC_BUSY_AT) {   /* title must take pictures */
            const unsigned long long now = ps3_ms_now();
            if (!s_vdec_busy_since[handle] || s_vdec_busy_gen[handle] != g_ps3_host_pause_gen) {   /* (re)start; a pause restarts it */
                s_vdec_busy_since[handle] = now; s_vdec_busy_logged[handle] = 0; s_vdec_busy_gen[handle] = g_ps3_host_pause_gen;
            }
            else if ((now - s_vdec_busy_since[handle]) / 2000 > s_vdec_busy_logged[handle]) {   /* every 2 s while it lasts */
                s_vdec_busy_logged[handle]++;
                fprintf(stderr, "[cellVdec] queue full for %llu ms: the title is not taking pictures (handle %u)\n",
                        now - s_vdec_busy_since[handle], handle);
            }
            return (s32)CELL_VDEC_ERROR_BUSY;
        }
        s_vdec_busy_since[handle] = 0;
        v->auCount++;
        v->aus[v->auCount % VDEC_AU_RING] = au;
        v->newPics = 0;
        if (au.size) {   /* an empty packet would mean end of stream to FFmpeg */
            const unsigned long long t0 = vdec_us_now();
            vdec_ff_decode(v->ff, vm_ptr8(au.startAddr), au.size, v->auCount,
                           vdec_on_picture, v);
            vdec_st_max(&s_vdec_st_dec_us, t0);
        }
        vdec_notify(handle, CELL_VDEC_MSG_TYPE_AUDONE, CELL_OK);
        vdec_notify_new_pics(handle);
        return CELL_OK;
    }

    /* Step 1: Report AU consumed */
    vdec_notify(handle, CELL_VDEC_MSG_TYPE_AUDONE, CELL_OK);

    /* Step 2: Generate a dummy PICOUT callback.
     * Without FFmpeg, we can't actually decode video. But games expect the
     * PICOUT callback to fire for each AU, so we generate a placeholder
     * picture. Games that only check for completion (not pixel data) will
     * proceed correctly. */
    v->auCount++;
    memset(&v->lastPic, 0, sizeof(v->lastPic));
    v->lastPic.codecType = v->codecType;
    v->lastPic.startAddr = au.startAddr;
    v->lastPic.size      = au.size;
    v->lastPic.auNum     = v->auCount;
    v->lastPic.pts       = au.pts;
    v->lastPic.dts       = au.dts;
    v->lastPic.userData  = au.userData;
    v->lastPic.status    = 0; /* OK */
    v->lastPic.picFmt    = CELL_VDEC_PIC_FMT_YUV420P;
    v->lastPic.width     = v->width ? v->width : 1280;
    v->lastPic.height    = v->height ? v->height : 720;
    v->hasPic = 1;

    vdec_notify(handle, CELL_VDEC_MSG_TYPE_PICOUT, CELL_OK);

    return CELL_OK;
}

/* Guest-resident pic items. cellVdecGetPicItem hands the title a POINTER to a
 * CellVdecPicItem, so it has to live in guest memory, big-endian; writing
 * &host_struct through the guest's out-pointer crashed Resistance: Fall of Man
 * inside its PICOUT callback. One 0x100-byte block per decoder after cellAdec's
 * scratch (VM_HLE_INJECT_BASE + 0x40000..0x50000): the item at +0, the codec
 * info it points to at +0x80.
 *
 * Guest CellVdecPicItem: +0x00 codecType, +0x04 startAddr, +0x08 size,
 * +0x0C u8 auNum, +0x10 auPts[2] {upper,lower}, +0x20 auDts[2],
 * +0x30 u64 auUserData[2], +0x40 status, +0x44 attr (0 normal, 1 skipped),
 * +0x48 picInfo. CellVdecAvcInfo and CellVdecMpeg2Info both begin with
 * u16 horizontalSize, u16 verticalSize; the rest of the info block is zero. */
#define VDEC_ITEM_EA(h)  (VM_HLE_INJECT_BASE + 0x50000u + (u32)(h) * 0x100u)
#define VDEC_INFO_EA(h)  (VDEC_ITEM_EA(h) + 0x80u)

static void vdec_write_item(CellVdecHandle handle, const CellVdecPicItem* p)
{
    const VdecSlot* v = &s_vdec[handle];
    u32 it = VDEC_ITEM_EA(handle), info = VDEC_INFO_EA(handle);
    for (u32 o = 0; o < 0x100; o += 4) vm_write32(it + o, 0);
    vm_write32(it + 0x00, v->codecType);
    vm_write32(it + 0x04, p->startAddr);
    vm_write32(it + 0x08, p->size);
    vm_write8 (it + 0x0C, 1);                          /* one AU per picture */
    vm_write32(it + 0x10, (u32)(p->pts >> 32));        /* auPts[0] */
    vm_write32(it + 0x14, (u32)p->pts);
    vm_write32(it + 0x18, 0xFFFFFFFFu);                /* auPts[1]: unused */
    vm_write32(it + 0x1C, 0xFFFFFFFFu);
    vm_write32(it + 0x20, (u32)(p->dts >> 32));        /* auDts[0] */
    vm_write32(it + 0x24, (u32)p->dts);
    vm_write32(it + 0x28, 0xFFFFFFFFu);
    vm_write32(it + 0x2C, 0xFFFFFFFFu);
    vm_write64(it + 0x30, p->userData);                /* auUserData[0] */
    vm_write32(it + 0x40, 0);                          /* status: OK */
    vm_write32(it + 0x44, 0);                          /* attr: normal */
    vm_write32(it + 0x48, info);
    vm_write16(info + 0, p->width);
    vm_write16(info + 2, p->height);
}

/* The decoder path also reports the picture type.
 * ASSUMPTION (field order of the SDK's CellVdecAvcInfo / CellVdecMpeg2Info,
 * not yet checked against a title):
 *   AVC   +0x04 u8 pictureType[2] (0 I, 1 P, 2 B, 3 unknown),
 *         +0x06 u8 idrPictureFlag;
 *   MPEG2 +0x12 u8 picture_coding_type[2] (1 I, 2 P, 3 B, as in the bitstream).
 * pict_type is FFmpeg's (1 I, 2 P, 3 B, 0 none). */
static void vdec_write_pic_type(CellVdecHandle handle, const VdecPic* q)
{
    u32 info = VDEC_INFO_EA(handle);
    int t = q->pictType;
    if (s_vdec[handle].codecType == CELL_VDEC_CODEC_TYPE_AVC) {
        vm_write8(info + 0x04, (u8)(t >= 1 && t <= 3 ? t - 1 : 3));
        vm_write8(info + 0x05, 3);
        vm_write8(info + 0x06, (u8)(q->key && t == 1));
    } else if (s_vdec[handle].codecType == CELL_VDEC_CODEC_TYPE_MPEG2) {
        /* CellVdecMpeg2Info: +4 aspect_ratio_information, +5 frame_rate_code,
         * +6 progressive_sequence. GoW:A's player paces pictures by
         * time x the rate it looks up from frame_rate_code; left 0
         * ("forbidden") the rate was 0 and only the first picture was ever
         * taken. Codes are the MPEG-2 ones: 1 23.976 .. 8 60. */
        static const u32 code_ticks[9] = { 0, 3754, 3750, 3600, 3003, 3000, 1800, 1502, 1500 };
        u8 code = 4;                                   /* 29.97 when unknown */
        u32 best = ~0u;
        if (q->frameTicks)
            for (u8 c = 1; c <= 8; c++) {
                u32 d = q->frameTicks > code_ticks[c] ? q->frameTicks - code_ticks[c]
                                                      : code_ticks[c] - q->frameTicks;
                if (d < best) { best = d; code = c; }
            }
        vm_write8(info + 0x04, (u8)(q->item.width * 9u == q->item.height * 16u ? 3 : 2));
        vm_write8(info + 0x05, code);
        vm_write8(info + 0x06, 1);
        vm_write8(info + 0x12, (u8)(t >= 1 && t <= 3 ? t : 0));
    }
}

/* cellVdecGetPicItem(handle, &item): the NEXT picture's item, without
 * consuming it; cellVdecGetPicture is what takes it off the queue. */
s32 cellVdecGetPicItem(CellVdecHandle handle, const CellVdecPicItem** picItem)
{
    u32 out = (u32)(uintptr_t)picItem;
    if (handle >= MAX_VDEC || !s_vdec[handle].in_use || !out)
        return (s32)CELL_VDEC_ERROR_ARG;
    const VdecSlot* v = &s_vdec[handle];
    if (v->ff) {
        if (!v->qCount)
            return (s32)CELL_VDEC_ERROR_EMPTY;
        const VdecPic* q = &v->queue[v->qHead];
        vdec_write_item(handle, &q->item);
        vdec_write_pic_type(handle, q);
        vm_write32(out, VDEC_ITEM_EA(handle));
        return CELL_OK;
    }
    if (!s_vdec[handle].hasPic)
        return (s32)CELL_VDEC_ERROR_EMPTY;
    vdec_write_item(handle, &v->lastPic);
    vm_write32(out, VDEC_ITEM_EA(handle));
    return CELL_OK;
}

/* cellVdecGetPicture(handle, format, outBuff): copy the next picture out in
 * the requested format and consume it. format is a guest CellVdecPicFormat
 * { u32 formatType; u32 colorMatrixType; u8 alpha; }; formatType 0 ARGB32,
 * 1 RGBA32, 2 UYVY422, 3 YUV420 planar.
 * With libavcodec the picture is the decoded one (vdec_take_picture). Without
 * it the picture is black at the item's size (1280x720 unless set); titles
 * that only pace playback on PICOUT/GetPicture run as they should. */
static s32 vdec_take_picture(VdecSlot* v, u32 dst, u32 type, u32 matrix, u8 alpha)
{
    if (!v->qCount)
        return (s32)CELL_VDEC_ERROR_EMPTY;
    VdecPic* q = &v->queue[v->qHead];
    v->qHead = (v->qHead + 1) % VDEC_QUEUE;
    v->qCount--;
    /* VDEC_DBG=<N>: where the first N pictures go and whether they hold an
     * image (mean luma/chroma of the decoded frame; 16/128/128 is black). */
    { static int cap = -1, n = 0;
      if (cap < 0) { const char* e = getenv("VDEC_DBG"); cap = e ? atoi(e) : 0; }
      if (cap && (n < cap || (n % 100) == 0)) {
          u32 w = q->item.width, h = q->item.height, cw = (w + 1) / 2;
          unsigned long long sy = 0, su = 0; u32 ny = 0, nu = 0;
          if (q->yuv && w && h) {
              for (u32 i = 0; i < w * h; i += 997) { sy += q->yuv[i]; ny++; }
              for (u32 i = 0; i < cw * ((h + 1) / 2); i += 499) { su += q->yuv[w * h + i]; nu++; }
          }
          printf("[VDEC] pic #%d %ux%u -> dst=0x%08X fmt=%u alpha=%u meanY=%llu meanU=%llu q=%u\n",
                 n, w, h, dst, type, alpha, ny ? sy / ny : 0ull, nu ? su / nu : 0ull, v->qCount);
      }
      n++; }
    /* VDEC_SAVE=<every>: write every <every>-th decoded picture as a greyscale
     * BMP (luma) to vdec_NNNN.bmp in the working directory -- the ground truth
     * to hold a screen capture against. */
    { static int every = -1, k = 0;
      if (every < 0) { const char* e = getenv("VDEC_SAVE"); every = e ? atoi(e) : 0; }
      if (every > 0 && (k++ % every) == 0 && q->yuv) {
          u32 w = q->item.width, h = q->item.height;
          char name[64]; snprintf(name, sizeof name, "logs/vdec_%04d.bmp", k - 1);
          FILE* f = fopen(name, "wb");
          if (f && w && h) {
              u32 rb = (w * 3 + 3) & ~3u, sz = 54 + rb * h;
              u8 hd[54] = {'B','M'};
              hd[2]=(u8)sz; hd[3]=(u8)(sz>>8); hd[4]=(u8)(sz>>16); hd[5]=(u8)(sz>>24);
              hd[10]=54; hd[14]=40;
              hd[18]=(u8)w; hd[19]=(u8)(w>>8); hd[22]=(u8)h; hd[23]=(u8)(h>>8);
              hd[26]=1; hd[28]=24;
              fwrite(hd, 1, 54, f);
              u8* row = (u8*)calloc(1, rb);
              for (u32 y = 0; y < h && row; y++) {
                  const u8* src = q->yuv + (size_t)(h - 1 - y) * w;
                  for (u32 x = 0; x < w; x++) row[x*3] = row[x*3+1] = row[x*3+2] = src[x];
                  fwrite(row, 1, rb, f);
              }
              free(row);
          }
          if (f) fclose(f);
      } }
#ifndef R1_NATIVE_CE_HOST
    /* TRACE_AT_PIC=<pic>,<count>: at that picture, trace the next <count>
     * FIFO methods (cellGcmSys [mtrace]) -- what a frame of playback draws. */
    { static int at = -2, cnt = 0, seen = 0;
      if (at == -2) { const char* e = getenv("TRACE_AT_PIC"); at = -1;
                      if (e && sscanf(e, "%d,%d", &at, &cnt) != 2) at = -1; }
      extern volatile int g_rfom_trace_left;
      if (at >= 0 && seen++ == at) {
          printf("[mtrace] armed at picture %d for %d methods\n", at, cnt);
          g_rfom_trace_left = cnt;
      } }
#endif
    if (dst) {                                         /* NULL: a skip */
        const unsigned long long t0 = vdec_us_now();
        vdec_store_picture(dst, q->yuv, q->item.width, q->item.height,
                           type, matrix, alpha);
        vdec_st_max(&s_vdec_st_out_us, t0);
        s_vdec_st_taken++;
        s_vdec_tr_seq++; s_vdec_tr_dst = dst; s_vdec_tr_pts = q->item.pts;
        if (cellVdec_movie_trace())
            fprintf(stderr, "[mtr] take t=%llu seq=%u pts=%llu dst=0x%08X q=%u%c", t0, s_vdec_tr_seq,
                    (unsigned long long)q->item.pts, dst, v->qCount, 10);
        vdec_tr_note(dst, s_vdec_tr_seq);
    } else { s_vdec_st_skipped++;
        if (cellVdec_movie_trace())
            fprintf(stderr, "[mtr] skip t=%llu pts=%llu%c", vdec_us_now(), (unsigned long long)q->item.pts, 10); }
    free(q->yuv);
    q->yuv = NULL;
    return CELL_OK;
}

s32 cellVdecGetPicture(CellVdecHandle handle, const void* format, void* outBuff)
{
    u32 fmt_ea = (u32)(uintptr_t)format, dst = (u32)(uintptr_t)outBuff;
    if (handle >= MAX_VDEC || !s_vdec[handle].in_use || !fmt_ea)
        return (s32)CELL_VDEC_ERROR_ARG;
    VdecSlot* v = &s_vdec[handle];
    if (v->ff)
        return vdec_take_picture(v, dst, vm_read32(fmt_ea + 0),
                                 vm_read32(fmt_ea + 4), vm_read8(fmt_ea + 8));
    if (!v->hasPic)
        return (s32)CELL_VDEC_ERROR_EMPTY;
    v->hasPic = 0;
    if (!dst)
        return CELL_OK;                                /* a skip: consume only */

    u32 type  = vm_read32(fmt_ea + 0);
    u8  alpha = vm_read8(fmt_ea + 8);
    u32 w = v->lastPic.width, h = v->lastPic.height;
    u8 row[4096 * 4];
    u32 rowlen;
    switch (type) {
    case 0: case 1:                                    /* ARGB32 / RGBA32 */
        rowlen = w * 4; memset(row, 0, rowlen);
        for (u32 x = 0; x < w; x++) row[x * 4 + (type == 0 ? 0 : 3)] = alpha;
        break;
    case 2:                                            /* UYVY: U Y V Y */
        rowlen = w * 2;
        for (u32 x = 0; x < rowlen; x += 2) { row[x] = 0x80; row[x + 1] = 0x10; }
        break;
    default: {                                         /* YUV420 planar */
        memset(row, 0x10, w);
        for (u32 y = 0; y < h; y++) guest_struct_store(dst + y * w, row, w);
        memset(row, 0x80, w / 2);
        u32 c = dst + w * h;
        for (u32 y = 0; y < h; y++) guest_struct_store(c + y * (w / 2), row, w / 2);
        return CELL_OK; }
    }
    for (u32 y = 0; y < h; y++) guest_struct_store(dst + y * rowlen, row, rowlen);
    return CELL_OK;
}

/* cellVdecGetPictureExt(handle, format2, outBuff, arg4): GetPicture with a
 * CellVdecPicFormat2. ASSUMPTION (SDK field order): +0 u32 formatType,
 * +4 u32 colorMatrixType, +8 u32 unk0, +0xC u8 alpha; arg4 is unused here.
 * Without a decoder this does what the call did before it was implemented
 * (an unregistered import): return CELL_OK and touch nothing. */
s32 cellVdecGetPictureExt(CellVdecHandle handle, const void* format,
                          void* outBuff, u32 arg4)
{
    (void)arg4;
    u32 fmt_ea = (u32)(uintptr_t)format, dst = (u32)(uintptr_t)outBuff;
    if (handle >= MAX_VDEC || !s_vdec[handle].in_use || !s_vdec[handle].ff)
        return CELL_OK;
    if (!fmt_ea)
        return (s32)CELL_VDEC_ERROR_ARG;
    return vdec_take_picture(&s_vdec[handle], dst, vm_read32(fmt_ea + 0),
                             vm_read32(fmt_ea + 4), vm_read8(fmt_ea + 0xC));
}

s32 cellVdecSetFrameRate(CellVdecHandle handle, u32 frameRateCode)
{
    printf("[cellVdec] SetFrameRate(handle=%u, code=%u)\n",
           handle, frameRateCode);

    if (handle >= MAX_VDEC || !s_vdec[handle].in_use)
        return (s32)CELL_VDEC_ERROR_ARG;

    return CELL_OK;
}
