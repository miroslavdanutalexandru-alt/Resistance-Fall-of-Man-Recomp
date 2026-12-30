/* D7a: OLD rsx_d3d12_backend.c's F12 / PrtScn screenshot (1597-1601, 1817-1906, 2007-2030, 3536-3605)
 * for the CE Vulkan engine. r1_ce_window.c asks (g_r1_shot_req, RSX_SCREENSHOT=0 off); the engine copies
 * the frame it presents to a host buffer, and after the submit a thread writes
 * screenshots\RFOM_YYYYMMDD_HHMMSS_mmm.png (24-bit BGR, WIC) and shows OLD's toast.
 * The picture is the frame before the window blit (no letterbox bars); with RSX_HDR, the SDR frame
 * before the HDR pass. Included by rsx_vulkan_encode.inc with R1_SHOT_ENGINE, and by test_r1_shot.c. */
#ifndef R1_SHOT_H
#define R1_SHOT_H
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

extern volatile long g_r1_shot_req;
extern void (*volatile g_r1_shot_toast)(const char* title, const char* text, char badge);
/* D7b: the scripted benchmark's shots (port_bench_shot) finished, written or not; rfom_pcextra.cpp
 * quits only after all of them, so ExitProcess never cuts a write short */
extern volatile long g_r1_shot_bench_done;

/* VkFormat -> 1 RGBA8, 2 BGRA8, 0 = not written */
static int r1_shot_mode(unsigned fmt)
{
    switch (fmt) {
    case 37: case 43: return 1;   /* VK_FORMAT_R8G8B8A8_UNORM / _SRGB */
    case 44: case 50: return 2;   /* VK_FORMAT_B8G8R8A8_UNORM / _SRGB */
    default: return 0;
    }
}

/* one row to 8-bit BGR for the PNG encoder (alpha dropped, as OLD) */
static void r1_shot_row(int mode, const unsigned char* s, unsigned char* d, unsigned w)
{
    for (unsigned x = 0; x < w; x++) {
        if (mode == 1) { d[x * 3 + 0] = s[x * 4 + 2]; d[x * 3 + 1] = s[x * 4 + 1]; d[x * 3 + 2] = s[x * 4 + 0]; }
        else           { d[x * 3 + 0] = s[x * 4 + 0]; d[x * 3 + 1] = s[x * 4 + 1]; d[x * 3 + 2] = s[x * 4 + 2]; }
    }
}

static void r1_shot_name(wchar_t* out, size_t n, const SYSTEMTIME* st)
{
    _snwprintf(out, n, L"screenshots\\RFOM_%04u%02u%02u_%02u%02u%02u_%03u.png",
               st->wYear, st->wMonth, st->wDay, st->wHour, st->wMinute, st->wSecond, st->wMilliseconds);
    if (n) out[n - 1] = 0;
}

static int r1_shot_png(const wchar_t* path, const unsigned char* bgr, unsigned w, unsigned h)
{
    const unsigned stride = w * 3;
    int ok = 0;
    const HRESULT ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory* f = NULL; IWICStream* ws = NULL; IWICBitmapEncoder* enc = NULL;
    IWICBitmapFrameEncode* fr = NULL; IPropertyBag2* pb = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void**)&f)) && f &&
        SUCCEEDED(f->lpVtbl->CreateStream(f, &ws)) && ws &&
        SUCCEEDED(ws->lpVtbl->InitializeFromFilename(ws, path, GENERIC_WRITE)) &&
        SUCCEEDED(f->lpVtbl->CreateEncoder(f, &GUID_ContainerFormatPng, NULL, &enc)) && enc &&
        SUCCEEDED(enc->lpVtbl->Initialize(enc, (IStream*)ws, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->lpVtbl->CreateNewFrame(enc, &fr, &pb)) && fr &&
        SUCCEEDED(fr->lpVtbl->Initialize(fr, pb)) &&
        SUCCEEDED(fr->lpVtbl->SetSize(fr, w, h))) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
        if (SUCCEEDED(fr->lpVtbl->SetPixelFormat(fr, &pf)) && IsEqualGUID(&pf, &GUID_WICPixelFormat24bppBGR) &&
            SUCCEEDED(fr->lpVtbl->WritePixels(fr, h, stride, stride * h, (BYTE*)bgr)) &&
            SUCCEEDED(fr->lpVtbl->Commit(fr)) && SUCCEEDED(enc->lpVtbl->Commit(enc))) ok = 1;
    }
    if (pb) pb->lpVtbl->Release(pb);
    if (fr) fr->lpVtbl->Release(fr);
    if (enc) enc->lpVtbl->Release(enc);
    if (ws) ws->lpVtbl->Release(ws);
    if (f) f->lpVtbl->Release(f);
    if (SUCCEEDED(ci)) CoUninitialize();
    return ok;
}

/* bench: the benchmark's PNG path (OLD PcShot.bench); empty = a user shot */
typedef struct { unsigned char* px; unsigned w, h, pitch; int mode; wchar_t bench[MAX_PATH]; } R1Shot;

/* the writer (OLD pc_shot_thread): takes and frees s; 1 = written. A benchmark shot goes to its
 * own path, without the toast (OLD), and counts in g_r1_shot_bench_done. */
static int r1_shot_save(R1Shot* s)
{
    CreateDirectoryA("screenshots", NULL);
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t path[MAX_PATH];
    r1_shot_name(path, MAX_PATH, &st);
    const int bench = s->bench[0] != 0;
    if (bench) wcscpy_s(path, MAX_PATH, s->bench);
    const unsigned stride = s->w * 3;
    unsigned char* bgr = (unsigned char*)malloc((size_t)stride * s->h);
    int ok = 0;
    if (bgr) {
        for (unsigned y = 0; y < s->h; y++) r1_shot_row(s->mode, s->px + (size_t)y * s->pitch, bgr + (size_t)y * stride, s->w);
        ok = r1_shot_png(path, bgr, s->w, s->h);
        free(bgr);
    }
    fprintf(stderr, ok ? "[screenshot] saved %ls (%ux%u)%c" : "[screenshot] FAILED writing %ls (%ux%u)%c", path, s->w, s->h, 10);
    void (*toast)(const char*, const char*, char) = g_r1_shot_toast;
    if (toast && !bench) {
        char t[MAX_PATH + 32]; snprintf(t, sizeof t, "%ls (%ux%u)", path, s->w, s->h);
        toast(ok ? "Screenshot saved" : "Screenshot FAILED", t, 0);
    }
    free(s->px); free(s);
    if (bench) InterlockedIncrement(&g_r1_shot_bench_done);
    return ok;
}
static DWORD WINAPI r1_shot_thread(LPVOID a) { r1_shot_save((R1Shot*)a); return 0; }

#ifdef R1_SHOT_ENGINE
volatile long g_r1_shot_req;
void (*volatile g_r1_shot_toast)(const char* title, const char* text, char badge);
volatile long g_r1_shot_bench_done;
static wchar_t s_r1_shot_bench[MAX_PATH]; static volatile long s_r1_shot_bench_on;
static struct { VkBuffer buf; MemAlloc mem; u32 w, h; int mode; wchar_t bench[MAX_PATH]; } s_r1_shot;

/* D7b, OLD rsx_d3d12_backend.c 1598-1601: the scripted benchmark (rfom_pcextra.cpp), the next
 * presented frame to this PNG, without the toast */
void port_bench_shot(const wchar_t* path)
{
    wcsncpy_s(s_r1_shot_bench, MAX_PATH, path, _TRUNCATE);
    InterlockedExchange(&s_r1_shot_bench_on, 1);
    InterlockedExchange(&g_r1_shot_req, 1);
}

/* in the frame's command buffer, outside a render pass: o's pixels to a host buffer */
static void r1_shot_grab(EngObj* o)
{
    if (!o || s_r1_shot.buf || !g_r1_shot_req) return;
    InterlockedExchange(&g_r1_shot_req, 0);
    const int bench = InterlockedExchange(&s_r1_shot_bench_on, 0) != 0;
    const int mode = o->kind == OBJ_DEPTH ? 0 : r1_shot_mode((unsigned)o->fmt);
    if (!mode || !o->w || !o->h) {
        fprintf(stderr, "[screenshot] format %d not supported%c", (int)o->fmt, 10);
        if (bench) InterlockedIncrement(&g_r1_shot_bench_done);
        return;
    }
    const VkDeviceSize bytes = (VkDeviceSize)o->w * o->h * 4;
    s_r1_shot.buf = make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, HOST_MEM | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, &s_r1_shot.mem);
    if (!s_r1_shot.buf) s_r1_shot.buf = make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, HOST_MEM, &s_r1_shot.mem);
    if (!s_r1_shot.buf) {
        fprintf(stderr, "[screenshot] no memory for %ux%u%c", o->w, o->h, 10);
        if (bench) InterlockedIncrement(&g_r1_shot_bench_done);
        return;
    }
    s_r1_shot.w = o->w; s_r1_shot.h = o->h; s_r1_shot.mode = mode;
    s_r1_shot.bench[0] = 0;
    if (bench) wcscpy_s(s_r1_shot.bench, MAX_PATH, s_r1_shot_bench);
    render_end();
    obj_layout(o, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    s_bar_global = 1; bar_flush();
    VkBufferImageCopy c = {0};
    c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.layerCount = 1;
    c.imageExtent.width = o->w; c.imageExtent.height = o->h; c.imageExtent.depth = 1;
    vkCmdCopyImageToBuffer(s_cmd, o->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s_r1_shot.buf, 1, &c);
    VkMemoryBarrier hb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(s_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
}

/* after the submit that holds the copy: wait for it, hand the pixels to the writer */
static void r1_shot_after(u64 f)
{
    if (!s_r1_shot.buf) return;
    fence_wait(f);
    const u8* p = mem_ptr(&s_r1_shot.mem);
    const size_t bytes = (size_t)s_r1_shot.w * s_r1_shot.h * 4;
    R1Shot* s = p ? (R1Shot*)calloc(1, sizeof *s) : NULL;
    if (s && (s->px = (unsigned char*)malloc(bytes)) != NULL) {
        memcpy(s->px, p, bytes);
        s->w = s_r1_shot.w; s->h = s_r1_shot.h; s->pitch = s_r1_shot.w * 4; s->mode = s_r1_shot.mode;
        wcscpy_s(s->bench, MAX_PATH, s_r1_shot.bench);
        const HANDLE t = CreateThread(NULL, 0, r1_shot_thread, s, 0, NULL);
        if (t) CloseHandle(t); else r1_shot_save(s);
    } else {
        free(s);
        fprintf(stderr, "[screenshot] FAILED (readback)%c", 10);
        if (s_r1_shot.bench[0]) InterlockedIncrement(&g_r1_shot_bench_done);
    }
    vkDestroyBuffer(s_dev, s_r1_shot.buf, NULL);
    mem_free(&s_r1_shot.mem);
    memset(&s_r1_shot, 0, sizeof s_r1_shot);
}
#endif
#endif
