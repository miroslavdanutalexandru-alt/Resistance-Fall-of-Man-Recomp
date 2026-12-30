/* D7a: OLD's F12 / PrtScn screenshot on the CE Vulkan engine (r1_shot.h): the format map, the BGR
 * rows, OLD's file name, a real PNG read back through WIC, the engine's grab / after with stub Vulkan
 * calls, and the hooks' places in the generated rsx_vulkan_encode.inc. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;

/* the engine statics r1_shot.h uses (rsx_vulkan_engine.c / rsx_vulkan_encode.inc) */
typedef enum { OBJ_NONE = 0, OBJ_TEXTURE, OBJ_COLOR, OBJ_DEPTH } EngObjKind;
typedef struct { int block; VkDeviceSize off, size; } MemAlloc;
typedef struct { EngObjKind kind; VkFormat fmt; VkImage img; u32 w, h; VkImageLayout layout; } EngObj;
#define HOST_MEM (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
static VkDevice s_dev; static VkCommandBuffer s_cmd; static int s_bar_global;
static int n_make, n_make_fail_cached, n_make_fail_all, n_make_unmapped, n_render_end, n_flush, n_copy, n_hostbar, n_destroy, n_free, n_wait;
static VkDeviceSize last_bytes; static VkMemoryPropertyFlags last_want; static u64 last_wait;
static VkBufferImageCopy last_copy; static VkImageLayout copy_layout_seen;
static u8 s_mapped[64 * 4 * 4];
static int seq, seq_layout, seq_copy, seq_bar;
static VkBuffer make_buffer(VkDeviceSize bytes, VkBufferUsageFlags usage, VkMemoryPropertyFlags want, MemAlloc* mem)
{
    ++n_make; last_bytes = bytes; last_want = want; (void)usage;
    if (n_make_fail_all || (n_make_fail_cached && (want & VK_MEMORY_PROPERTY_HOST_CACHED_BIT))) return VK_NULL_HANDLE;
    mem->block = n_make_unmapped ? 4 : 3; mem->off = 0; mem->size = bytes;
    return (VkBuffer)(uintptr_t)0xB0F;
}
static void render_end(void) { ++n_render_end; }
static void obj_layout(EngObj* o, VkImageLayout to) { o->layout = to; seq_layout = ++seq; }
static void bar_flush(void) { ++n_flush; s_bar_global = 0; }
static void fence_wait(u64 v) { ++n_wait; last_wait = v; }
static u8* mem_ptr(const MemAlloc* a) { return a->block == 3 ? s_mapped : NULL; }
static void mem_free(MemAlloc* a) { ++n_free; memset(a, 0, sizeof *a); }
VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage img, VkImageLayout l, VkBuffer b,
                                                  uint32_t n, const VkBufferImageCopy* r)
{
    (void)cb; (void)img; (void)b; (void)n;
    ++n_copy; last_copy = *r; copy_layout_seen = l; seq_copy = ++seq;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags ss, VkPipelineStageFlags ds,
    VkDependencyFlags f, uint32_t nm, const VkMemoryBarrier* m, uint32_t nb, const VkBufferMemoryBarrier* b,
    uint32_t ni, const VkImageMemoryBarrier* i)
{
    (void)cb; (void)f; (void)nb; (void)b; (void)ni; (void)i;
    if (ss == VK_PIPELINE_STAGE_TRANSFER_BIT && ds == VK_PIPELINE_STAGE_HOST_BIT && nm == 1 &&
        m->srcAccessMask == VK_ACCESS_TRANSFER_WRITE_BIT && m->dstAccessMask == VK_ACCESS_HOST_READ_BIT) { ++n_hostbar; seq_bar = ++seq; }
}
VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks* a) { (void)d; (void)b; (void)a; ++n_destroy; }

#define R1_SHOT_ENGINE
#include "r1_shot.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static HANDLE s_toast_ev; static char s_toast_title[64], s_toast_text[400]; static int s_toasts;
static void toast(const char* t, const char* x, char b)
{
    (void)b; ++s_toasts;
    snprintf(s_toast_title, sizeof s_toast_title, "%s", t); snprintf(s_toast_text, sizeof s_toast_text, "%s", x);
    SetEvent(s_toast_ev);
}

/* the PNG back through WIC as 24bpp BGR */
static int png_read(const wchar_t* path, unsigned char* bgr, unsigned w, unsigned h)
{
    int ok = 0;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory* f = NULL; IWICBitmapDecoder* d = NULL; IWICBitmapFrameDecode* fr = NULL; IWICFormatConverter* cv = NULL;
    UINT fw = 0, fh = 0;
    if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void**)&f)) &&
        SUCCEEDED(f->lpVtbl->CreateDecoderFromFilename(f, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) &&
        SUCCEEDED(d->lpVtbl->GetFrame(d, 0, &fr)) && SUCCEEDED(fr->lpVtbl->GetSize(fr, &fw, &fh)) && fw == w && fh == h &&
        SUCCEEDED(f->lpVtbl->CreateFormatConverter(f, &cv)) &&
        SUCCEEDED(cv->lpVtbl->Initialize(cv, (IWICBitmapSource*)fr, &GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(cv->lpVtbl->CopyPixels(cv, NULL, w * 3, w * 3 * h, bgr))) ok = 1;
    if (cv) cv->lpVtbl->Release(cv);
    if (fr) fr->lpVtbl->Release(fr);
    if (d) d->lpVtbl->Release(d);
    if (f) f->lpVtbl->Release(f);
    CoUninitialize();
    return ok;
}

static void test_pure(void)
{
    CHECK(r1_shot_mode(VK_FORMAT_R8G8B8A8_UNORM) == 1 && r1_shot_mode(VK_FORMAT_R8G8B8A8_SRGB) == 1);
    CHECK(r1_shot_mode(VK_FORMAT_B8G8R8A8_UNORM) == 2 && r1_shot_mode(VK_FORMAT_B8G8R8A8_SRGB) == 2);
    CHECK(r1_shot_mode(VK_FORMAT_A2B10G10R10_UNORM_PACK32) == 0 && r1_shot_mode(VK_FORMAT_R16G16B16A16_SFLOAT) == 0);
    CHECK(r1_shot_mode(VK_FORMAT_D24_UNORM_S8_UINT) == 0 && r1_shot_mode(0) == 0);
    const unsigned char px[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    unsigned char o[6];
    r1_shot_row(1, px, o, 2);
    CHECK(o[0] == 30 && o[1] == 20 && o[2] == 10 && o[3] == 70 && o[4] == 60 && o[5] == 50);
    r1_shot_row(2, px, o, 2);
    CHECK(o[0] == 10 && o[1] == 20 && o[2] == 30 && o[3] == 50 && o[4] == 60 && o[5] == 70);
    SYSTEMTIME st = {0};
    st.wYear = 2024; st.wMonth = 3; st.wDay = 7; st.wHour = 9; st.wMinute = 5; st.wSecond = 4; st.wMilliseconds = 12;
    wchar_t n[MAX_PATH];
    r1_shot_name(n, MAX_PATH, &st);
    CHECK(!wcscmp(n, L"screenshots\\RFOM_20240307_090504_012.png"));
}

static void wait_toast(int want)
{
    WaitForSingleObject(s_toast_ev, 10000);
    CHECK(s_toasts == want);
}

/* the newest screenshots\RFOM_*.png */
static int newest(wchar_t* out)
{
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(L"screenshots\\RFOM_*.png", &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    wchar_t best[MAX_PATH] = L"";
    do { if (wcscmp(fd.cFileName, best) > 0) wcscpy(best, fd.cFileName); } while (FindNextFileW(h, &fd));
    FindClose(h);
    _snwprintf(out, MAX_PATH, L"screenshots\\%ls", best);
    return 1;
}

static void clean_dir(void)
{
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(L"screenshots\\*.png", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { wchar_t p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"screenshots\\%ls", fd.cFileName); DeleteFileW(p); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(L"screenshots");
}

static void test_save(void)
{
    /* r1_shot_save itself: a 3x2 RGBA frame with a padded pitch, written and read back */
    R1Shot* s = (R1Shot*)calloc(1, sizeof *s);
    s->w = 3; s->h = 2; s->pitch = 16; s->mode = 1;
    s->px = (unsigned char*)calloc(1, 32);
    for (unsigned y = 0; y < 2; y++)
        for (unsigned x = 0; x < 3; x++) {
            unsigned char* p = s->px + y * 16 + x * 4;
            p[0] = (unsigned char)(10 + x * 40); p[1] = (unsigned char)(100 + y * 50); p[2] = (unsigned char)(200 - x * 30 - y); p[3] = 9;
        }
    g_r1_shot_toast = toast; s_toasts = 0; ResetEvent(s_toast_ev);
    CHECK(r1_shot_save(s) == 1);
    CHECK(s_toasts == 1 && !strcmp(s_toast_title, "Screenshot saved") && strstr(s_toast_text, "(3x2)") &&
          strstr(s_toast_text, "screenshots\\RFOM_") && strstr(s_toast_text, ".png"));
    wchar_t path[MAX_PATH]; unsigned char bgr[18];
    CHECK(newest(path) && png_read(path, bgr, 3, 2));
    for (unsigned y = 0; y < 2; y++)
        for (unsigned x = 0; x < 3; x++) {
            const unsigned char* q = bgr + y * 9 + x * 3;
            CHECK(q[0] == 200 - x * 30 - y && q[1] == 100 + y * 50 && q[2] == 10 + x * 40);
        }
    clean_dir();
}

static void test_engine_half(void)
{
    EngObj o = {0};
    o.kind = OBJ_COLOR; o.fmt = VK_FORMAT_B8G8R8A8_UNORM; o.w = 4; o.h = 3; o.img = (VkImage)(uintptr_t)0x1AA;
    o.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    /* no request: nothing */
    g_r1_shot_req = 0;
    r1_shot_grab(&o); r1_shot_after(77);
    CHECK(n_make == 0 && n_copy == 0 && n_wait == 0 && n_render_end == 0);
    r1_shot_grab(NULL);
    /* a request: one copy of the whole image, the request taken */
    g_r1_shot_req = 1; seq = 0;
    r1_shot_grab(&o);
    CHECK(g_r1_shot_req == 0 && n_make == 1 && last_bytes == 4 * 3 * 4);
    CHECK(last_want == (HOST_MEM | VK_MEMORY_PROPERTY_HOST_CACHED_BIT));
    CHECK(n_render_end == 1 && o.layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && n_flush >= 1);
    CHECK(n_copy == 1 && copy_layout_seen == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    CHECK(last_copy.imageExtent.width == 4 && last_copy.imageExtent.height == 3 && last_copy.imageExtent.depth == 1);
    CHECK(last_copy.imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && last_copy.imageSubresource.layerCount == 1);
    CHECK(last_copy.bufferOffset == 0 && last_copy.bufferRowLength == 0);
    CHECK(n_hostbar == 1 && seq_layout < seq_copy && seq_copy < seq_bar);
    /* a second request while one is pending waits for the next frame */
    g_r1_shot_req = 1;
    r1_shot_grab(&o);
    CHECK(n_make == 1 && n_copy == 1 && g_r1_shot_req == 1);
    /* after the submit: wait for it, the pixels to the writer thread, the buffer freed */
    for (unsigned i = 0; i < 4 * 3; i++) { s_mapped[i * 4 + 0] = (u8)i; s_mapped[i * 4 + 1] = (u8)(i * 7); s_mapped[i * 4 + 2] = (u8)(250 - i); s_mapped[i * 4 + 3] = 255; }
    s_toasts = 0; ResetEvent(s_toast_ev); g_r1_shot_toast = toast;
    r1_shot_after(42);
    CHECK(n_wait == 1 && last_wait == 42 && n_destroy == 1 && n_free == 1 && s_r1_shot.buf == VK_NULL_HANDLE);
    memset(s_mapped, 0, sizeof s_mapped);   /* the writer has its own copy */
    wait_toast(1);
    CHECK(!strcmp(s_toast_title, "Screenshot saved") && strstr(s_toast_text, "(4x3)"));
    wchar_t path[MAX_PATH]; unsigned char bgr[4 * 3 * 3];
    CHECK(newest(path) && png_read(path, bgr, 4, 3));
    for (unsigned i = 0; i < 12; i++)
        CHECK(bgr[i * 3 + 0] == i && bgr[i * 3 + 1] == (u8)(i * 7) && bgr[i * 3 + 2] == 250 - i);
    clean_dir();
    /* the pending one now runs on the next frame */
    r1_shot_grab(&o);
    CHECK(g_r1_shot_req == 0 && n_make == 2 && n_copy == 2);
    s_toasts = 0; ResetEvent(s_toast_ev);
    r1_shot_after(43);
    wait_toast(1);
    clean_dir();
    /* depth or an unsupported format: the request is used up, nothing copied */
    o.kind = OBJ_DEPTH; o.fmt = VK_FORMAT_B8G8R8A8_UNORM; g_r1_shot_req = 1;
    r1_shot_grab(&o);
    CHECK(g_r1_shot_req == 0 && n_make == 2 && n_copy == 2 && s_r1_shot.buf == VK_NULL_HANDLE);
    o.kind = OBJ_COLOR; o.fmt = VK_FORMAT_R16G16B16A16_SFLOAT; g_r1_shot_req = 1;
    r1_shot_grab(&o);
    CHECK(g_r1_shot_req == 0 && n_make == 2 && n_copy == 2);
    r1_shot_after(44);
    CHECK(n_wait == 2);
    /* no cached host memory: plain host memory */
    o.fmt = VK_FORMAT_R8G8B8A8_UNORM; n_make_fail_cached = 1; g_r1_shot_req = 1;
    r1_shot_grab(&o);
    CHECK(n_make == 4 && last_want == HOST_MEM && n_copy == 3 && s_r1_shot.mode == 1);
    g_r1_shot_toast = NULL;   /* no toast: still written */
    r1_shot_after(45);
    CHECK(n_wait == 3 && s_r1_shot.buf == VK_NULL_HANDLE);
    { int got = 0; unsigned char z[4 * 3 * 3];
      for (int i = 0; i < 200 && !got; i++) { wchar_t p[MAX_PATH]; got = newest(p) && png_read(p, z, 4, 3); if (!got) Sleep(25); }
      CHECK(got); Sleep(50); }
    clean_dir();
}

/* D7b: the scripted benchmark's shots: their own path, no toast, each one counted when it is finished */
static long wait_done(long want)
{
    for (int i = 0; i < 400 && g_r1_shot_bench_done < want; i++) Sleep(25);
    return g_r1_shot_bench_done;
}

static void test_bench(void)
{
    g_r1_shot_toast = toast;
    CreateDirectoryW(L"run", NULL);
    /* the writer: the given path, no toast, counted; nothing in screenshots\ */
    R1Shot* s = (R1Shot*)calloc(1, sizeof *s);
    s->w = 2; s->h = 1; s->pitch = 8; s->mode = 2;
    s->px = (unsigned char*)calloc(1, 8);
    s->px[0] = 11; s->px[1] = 22; s->px[2] = 33; s->px[4] = 44; s->px[5] = 55; s->px[6] = 66;
    wcscpy(s->bench, L"run\\shot_10s.png");
    s_toasts = 0; g_r1_shot_bench_done = 0;
    CHECK(r1_shot_save(s) == 1);
    CHECK(s_toasts == 0 && g_r1_shot_bench_done == 1);
    { unsigned char bgr[6]; wchar_t n[MAX_PATH];
      CHECK(png_read(L"run\\shot_10s.png", bgr, 2, 1) && bgr[0] == 11 && bgr[2] == 33 && bgr[3] == 44 && bgr[5] == 66);
      CHECK(!newest(n)); }
    DeleteFileW(L"run\\shot_10s.png");
    /* a write that fails still counts (the run must not wait for it) */
    s = (R1Shot*)calloc(1, sizeof *s);
    s->w = 1; s->h = 1; s->pitch = 4; s->mode = 1; s->px = (unsigned char*)calloc(1, 4);
    wcscpy(s->bench, L"no_such_dir\\shot_1s.png");
    CHECK(r1_shot_save(s) == 0);
    CHECK(s_toasts == 0 && g_r1_shot_bench_done == 2);
    clean_dir();

    /* the engine: port_bench_shot asks for the next presented frame */
    EngObj o = {0};
    o.kind = OBJ_COLOR; o.fmt = VK_FORMAT_R8G8B8A8_UNORM; o.w = 4; o.h = 3; o.img = (VkImage)(uintptr_t)0x1AB;
    n_make_fail_cached = 0; g_r1_shot_req = 0; g_r1_shot_bench_done = 0; s_toasts = 0;
    port_bench_shot(L"run\\shot_30s.png");
    CHECK(g_r1_shot_req == 1);
    const int copies = n_copy;
    r1_shot_grab(&o);
    CHECK(g_r1_shot_req == 0 && n_copy == copies + 1 && !wcscmp(s_r1_shot.bench, L"run\\shot_30s.png"));
    for (unsigned i = 0; i < 12; i++) { s_mapped[i * 4 + 0] = (u8)(i * 3); s_mapped[i * 4 + 1] = (u8)(i + 100); s_mapped[i * 4 + 2] = (u8)(200 - i); }
    r1_shot_after(50);
    CHECK(s_r1_shot.bench[0] == 0);
    CHECK(wait_done(1) == 1 && s_toasts == 0);
    { unsigned char bgr[36]; wchar_t n[MAX_PATH];
      CHECK(png_read(L"run\\shot_30s.png", bgr, 4, 3));
      for (unsigned i = 0; i < 12; i++) CHECK(bgr[i * 3 + 0] == 200 - i && bgr[i * 3 + 1] == i + 100 && bgr[i * 3 + 2] == (u8)(i * 3));
      CHECK(!newest(n)); }
    DeleteFileW(L"run\\shot_30s.png");
    /* the next user shot (F12) is not a benchmark one: OLD's name, the toast, not counted */
    ResetEvent(s_toast_ev);
    g_r1_shot_req = 1;
    r1_shot_grab(&o);
    CHECK(s_r1_shot.bench[0] == 0);
    r1_shot_after(51);
    wait_toast(1);
    Sleep(50);
    CHECK(g_r1_shot_bench_done == 1);
    { wchar_t n[MAX_PATH]; CHECK(newest(n)); }
    clean_dir();
    /* shots the engine cannot take still count: unsupported format, no memory, no readback */
    s_toasts = 0;
    o.fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
    port_bench_shot(L"run\\a.png"); r1_shot_grab(&o);
    CHECK(g_r1_shot_bench_done == 2 && s_r1_shot.buf == VK_NULL_HANDLE);
    o.fmt = VK_FORMAT_R8G8B8A8_UNORM; n_make_fail_all = 1;
    port_bench_shot(L"run\\b.png"); r1_shot_grab(&o);
    CHECK(g_r1_shot_bench_done == 3 && s_r1_shot.buf == VK_NULL_HANDLE);
    n_make_fail_all = 0; n_make_unmapped = 1;
    port_bench_shot(L"run\\c.png"); r1_shot_grab(&o);
    CHECK(s_r1_shot.buf != VK_NULL_HANDLE && g_r1_shot_bench_done == 3);
    r1_shot_after(52);
    CHECK(g_r1_shot_bench_done == 4 && s_r1_shot.buf == VK_NULL_HANDLE);
    n_make_unmapped = 0;
    /* those used up the benchmark flag: a user shot that fails is not counted */
    o.fmt = VK_FORMAT_R16G16B16A16_SFLOAT; g_r1_shot_req = 1; r1_shot_grab(&o);
    CHECK(g_r1_shot_bench_done == 4 && s_toasts == 0);
    { WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(L"run\\*.png", &fd);
      CHECK(h == INVALID_HANDLE_VALUE); if (h != INVALID_HANDLE_VALUE) FindClose(h); }
    RemoveDirectoryW(L"run");
}

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    if (b) { b[fread(b, 1, (size_t)n, f)] = 0; }
    fclose(f);
    return b;
}

static const char* once(const char* src, const char* needle)
{
    const char* p = strstr(src, needle);
    CHECK(p != NULL);
    if (p) CHECK(strstr(p + 1, needle) == NULL);
    return p;
}

static void test_hooks(const char* path)
{
    char* src = slurp(path);
    CHECK(src != NULL);
    if (!src) return;
    /* file(CONFIGURE) writes native (CRLF) line ends: match the define and the include separately */
    const char* inc = once(src, "#define R1_SHOT_ENGINE");
    const char* inc_h = inc ? strstr(inc, "#include \"") : NULL;
    if (inc_h) { CHECK(inc_h - inc < 30); inc_h = strstr(inc_h, "/r1_shot.h\""); }
    const char* hdr = once(src, "r1_shot_grab(shown == present_surface ? src : eng_obj(shown));");
    const char* ho = once(src, "const u32 ho = eng_present_target_fmt(&s_hdr_obj, vw, vh, s_swap_fmt);");
    const char* blit = once(src, "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);");
    const char* sdr = once(src, "r1_shot_grab(src);");
    const char* wait = once(src, "if (wait || (present_surface && s_headless)) fence_wait(f);");
    const char* after = once(src, "r1_shot_after(f);");
    const char* submit = strstr(src, "vkQueueSubmit");
    CHECK(inc && inc_h && hdr && ho && blit && sdr && wait && after && submit);
    if (!(inc && inc_h && hdr && ho && blit && sdr && wait && after && submit)) { free(src); return; }
    CHECK(inc < hdr && inc_h - inc < 400);
    CHECK(hdr < ho && ho - hdr < 120);
    CHECK(blit < sdr && sdr - blit < 100);
    CHECK(ho < blit);   /* the HDR grab comes first: a pending copy stops the post-HDR one */
    CHECK(wait < after && after - wait < 80);
    { const char* s2 = strstr(blit, "vkQueueSubmit"); CHECK(s2 && s2 < wait); }
    free(src);
}

/* D7b in rfom_pcextra.cpp: CE play runs the scripted benchmark, takes its shots and quits only after
 * the writes; the headless host (no present) keeps BENCH_SHOTS off */
static void test_pcextra(const char* path)
{
    char* src = slurp(path);
    CHECK(src != NULL);
    if (!src) return;
    const char* def = once(src, "#if defined(R1_CE_USER_PLAY)\r\n/* D7b:");
    const char* on = def ? strstr(def, "#define R1_BENCH_SHOTS 1") : NULL;
    const char* els = def ? strstr(def, "#else") : NULL;
    CHECK(on && els && on < els);
    once(src, "g_r1_shot_bench_done - s_bench_done0 >= (long)s_bench_shots.size()");
    const char* parse = once(src, "s_bench_done0 = g_r1_shot_bench_done;");
    const char* env = once(src, "envs(\"BENCH_SHOTS\", \"\")");
    CHECK(parse && env && parse < env && env - parse < 80);
    const char* shot = once(src, "port_bench_shot(p);");
    CHECK(shot && !strncmp(shot - 27, "#ifdef R1_BENCH_SHOTS\r\n    ", 27));
    once(src, "if ((s_bench_shot_i >= s_bench_shots.size() && bench_shots_written()) || now_s() - s_bench_m1 > 125) {");
    const char* ui = once(src, "static void ui_tick(void* hwnd_, int focused, int other_prompt)");
    const char* gate = once(src, "#if !defined(R1_NATIVE_CE_HOST) || defined(R1_CE_USER_PLAY)\r\n    bench_tick(hwnd);");
    const char* key = ui ? strstr(ui, "bench_key_tick(focused, other_prompt);") : NULL;
    CHECK(ui && gate && key && ui < gate && gate < key && key - gate < 200);
    free(src);
}

int main(int argc, char** argv)
{
    s_toast_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    char tmp[MAX_PATH], dir[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    snprintf(dir, sizeof dir, "%sr1_shot_test_%lu", tmp, GetCurrentProcessId());
    CreateDirectoryA(dir, NULL);
    char old[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, old);
    SetCurrentDirectoryA(dir);
    test_pure();
    test_save();
    test_engine_half();
    test_bench();
    SetCurrentDirectoryA(old);
    RemoveDirectoryA(dir);
    if (argc > 1) test_hooks(argv[1]);
    else { fprintf(stderr, "FAIL no encode.inc path\n"); ++fails; }
    if (argc > 2) test_pcextra(argv[2]);
    else { fprintf(stderr, "FAIL no rfom_pcextra.cpp path\n"); ++fails; }
    if (fails) return 1;
    puts("r1_shot: ok");
    return 0;
}
