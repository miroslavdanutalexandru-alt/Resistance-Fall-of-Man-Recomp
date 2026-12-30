/* C11: OLD texture change detection on CE. RSX_TEXCSUM_EXACT (every byte of the full span) is
 * CE's eng_bytes_hash over eng_texture_slot_span; RSX_TEX_WRITEWATCH (OLD tw_poll) is ported as
 * r1_texwatch.c on the guest VM's MEM_WRITE_WATCH. argv[1] = 1 on / 0 off (RSX_TEX_WRITEWATCH=0),
 * argv[2] = generated draw engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "r1_texwatch.h"

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

uint8_t* vm_base;
static int n_vm_avail, n_vm_arm;
int vm_watch_available(void) { n_vm_avail++; return 0; }
uint64_t vm_watch_arm(uint32_t ea, uint32_t len, uint32_t* unwatched)
{ (void)ea; (void)len; n_vm_arm++; if (unwatched) *unwatched = 1; return 0; }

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
    if (b) {
        size_t k = 0;
        for (long i = 0; i < n; i++) if (b[i] != '\r') b[k++] = b[i];
        b[k] = 0;
    }
    fclose(f);
    return b;
}

/* OLD texwatch_mode (verbatim parse). */
static int old_mode(const char* e)
{
    int v = e ? atoi(e) : 1;
    if (v < 0) v = 0;
    if (v > 2) v = 2;
    return v;
}

/* CE eng_bytes_hash (x64 branch); its text is pinned against the engine below. */
#define ENG_BYTES_HASH_BODY \
"    const u64 P = 1099511628211ull;\n" \
"    u64 h[8];\n" \
"    for (int k = 0; k < 8; k++) h[k] = 1469598103934665603ull + (u64)k;\n" \
"    u32 i = 0;\n" \
"    for (; i + 64 <= span; i += 64) {\n" \
"        u64 w[8];\n" \
"        memcpy(w, src + i, sizeof w);\n" \
"        for (int k = 0; k < 8; k++) h[k] = (h[k] ^ w[k]) * P;\n" \
"    }\n" \
"    u64 hash = 1469598103934665603ull;\n" \
"    for (int k = 0; k < 8; k++) hash = (hash ^ h[k]) * P;\n" \
"    for (; i < span; i++) { hash ^= src[i]; hash *= P; }\n" \
"    return hash;\n"
static u64 eng_bytes_hash(const u8* src, u32 span)
{
    const u64 P = 1099511628211ull;
    u64 h[8];
    for (int k = 0; k < 8; k++) h[k] = 1469598103934665603ull + (u64)k;
    u32 i = 0;
    for (; i + 64 <= span; i += 64) {
        u64 w[8];
        memcpy(w, src + i, sizeof w);
        for (int k = 0; k < 8; k++) h[k] = (h[k] ^ w[k]) * P;
    }
    u64 hash = 1469598103934665603ull;
    for (int k = 0; k < 8; k++) hash = (hash ^ h[k]) * P;
    for (; i < span; i++) { hash ^= src[i]; hash *= P; }
    return hash;
}

/* OLD's sparse sum (RSX_TEXCSUM_EXACT=0): what the exact path exists to beat. */
static u32 old_sparse(const u8* base, u32 nbytes)
{
    u32 h = 2166136261u;
    u32 step = nbytes > 4096u ? nbytes / 1024u : 4u;
    for (u32 i = 0; i + 3 < nbytes; i += step) { u32 w; memcpy(&w, base + i, 4); h ^= w; h *= 16777619u; }
    return h;
}

static u64 arm(u32 ea, u32 len, u32* un) { *un = 99; return r1_tw_arm(ea, len, un); }

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: 1|0 rsx_draw_engine.c\n"); return 2; }
    const int expect_on = atoi(argv[1]);

    /* 1. Parse = OLD, CE's RSX_TEX_WATCH=0 also off, and the switch this process sees. */
    static const char* vals[] = { "0", "1", "2", "3", "-1", "00", "abc", "", " 2", "1junk" };
    CHECK(r1_tw_parse(NULL, NULL) == old_mode(NULL), "unset");
    for (unsigned i = 0; i < sizeof vals / sizeof vals[0]; i++) {
        CHECK(r1_tw_parse(vals[i], NULL) == old_mode(vals[i]), "parse '%s'", vals[i]);
        CHECK(r1_tw_parse(vals[i], "0") == 0, "RSX_TEX_WATCH=0 with '%s'", vals[i]);
        CHECK(r1_tw_parse(vals[i], "1") == old_mode(vals[i]), "RSX_TEX_WATCH=1 with '%s'", vals[i]);
    }
    CHECK((r1_tw_mode() != 0) == (expect_on != 0), "mode %d, expected on=%d", r1_tw_mode(), expect_on);

    /* 2. Fixture guest VM reserved like main.cpp alloc_guest_vm (MEM_WRITE_WATCH). */
    const SIZE_T vsz = 16u << 20;
    u8* watched = (u8*)VirtualAlloc(NULL, vsz, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    CHECK(watched && VirtualAlloc(watched, vsz, MEM_COMMIT, PAGE_READWRITE), "reserve");
    if (!watched) return 1;
    vm_base = watched;
    u32 un;
    if (expect_on) {
        CHECK(r1_tw_available() == 1 && n_vm_avail == 0, "available on the watched VM");
        const u32 A = 0x10000, An = 0x5000, B = 0x14800, Bn = 0x2000;   /* share page 0x14000 */
        const u64 a0 = arm(A, An, &un);
        CHECK(a0 && un == 0, "A watched (stamp %llu un %u)", a0, un);
        const u64 b0 = arm(B, Bn, &un);
        CHECK(b0 && un == 0, "B watched");
        CHECK(arm(A, An, &un) == a0 && arm(B, Bn, &un) == b0, "no write: stamps unchanged");
        watched[0x12345] ^= 1;                                   /* one byte, mid-texture */
        const u64 a1 = arm(A, An, &un);
        CHECK(a1 != a0 && un == 0, "a one-byte write changes A");
        CHECK(arm(A, An, &un) == a1, "taken in: A stable again");
        CHECK(arm(B, Bn, &un) == b0, "B untouched by A's page");
        watched[0x14900] = 7;                                    /* shared page */
        const u64 a2 = arm(A, An, &un);
        const u64 b2 = arm(B, Bn, &un);
        CHECK(a2 != a1, "shared-page write seen by A");
        CHECK(b2 != b0, "and still by B after A's reset");
        watched[0x30000] = 1; watched[A - 1] = 1; watched[0x17000] = 1;   /* neighbour pages */
        CHECK(arm(A, An, &un) == a2 && arm(B, Bn, &un) == b2, "writes outside the ranges ignored");
        /* a kernel write (ReadFile), which a page fault would not see */
        char tmp[MAX_PATH], dir[MAX_PATH];
        GetTempPathA(MAX_PATH, dir);
        GetTempFileNameA(dir, "r1t", 0, tmp);
        { FILE* f = fopen(tmp, "wb"); static u8 junk[8192]; memset(junk, 0x5A, sizeof junk); fwrite(junk, 1, sizeof junk, f); fclose(f); }
        HANDLE h = CreateFileA(tmp, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
        DWORD got = 0;
        CHECK(h != INVALID_HANDLE_VALUE && ReadFile(h, watched + 0x11000, 4096, &got, NULL) && got == 4096, "ReadFile");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        DeleteFileA(tmp);
        const u64 a3 = arm(A, An, &un);
        CHECK(a3 != a2 && un == 0, "ReadFile into A seen");
        CHECK(arm(B, Bn, &un) == b2, "ReadFile outside B ignored");
        /* every page of a larger texture, last byte included */
        const u32 C = 0x100000, Cn = 0x40001;
        u64 c = arm(C, Cn, &un);
        for (u32 off = 0; off < Cn; off += 0x1000) {
            watched[C + off] ^= 0x80;
            const u64 c1 = arm(C, Cn, &un);
            CHECK(c1 != c && un == 0, "C page at +0x%X", off);
            c = c1;
        }
        watched[C + Cn - 1] ^= 1;
        { const u64 c1 = arm(C, Cn, &un); CHECK(c1 != c, "C last byte"); c = c1; }
        /* what the watch cannot answer: the caller hashes */
        CHECK(arm(A, 0, &un) == 0 && un == 1, "empty range");
        CHECK(arm(0xFFFFF000u, 0x2000, &un) == 0 && un == 1, "past the 32-bit space");
        {   /* a watched VM larger than 4 GB (large-page layouts): the top page works, the next does not */
            u8* big = (u8*)VirtualAlloc(NULL, ((SIZE_T)1 << 32) + 0x10000, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
            if (big && VirtualAlloc(big + 0xFFFFE000u, 0x4000, MEM_COMMIT, PAGE_READWRITE)) {
                vm_base = big;
                const u64 t0 = arm(0xFFFFF000u, 0x1000, &un);
                CHECK(t0 && un == 0, "top page watched");
                big[0xFFFFFFFFu] = 1;
                CHECK(arm(0xFFFFF000u, 0x1000, &un) != t0, "top page write seen");
                CHECK(arm(0xFFFFF000u, 0x2000, &un) == 0 && un == 1, "page 2^20 is past the 32-bit space");
                vm_base = watched;
            }
            if (big) VirtualFree(big, 0, MEM_RELEASE);
        }
        u8* plain = (u8*)VirtualAlloc(NULL, 1u << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        vm_base = plain;
        CHECK(arm(0x1000, 0x1000, &un) == 0 && un == 1, "a reservation without MEM_WRITE_WATCH");
        vm_base = NULL;
        CHECK(arm(0x1000, 0x1000, &un) == 0 && un == 1 && !r1_tw_available(), "no VM");
        VirtualFree(plain, 0, MEM_RELEASE);
        CHECK(n_vm_arm == 0, "CE's fault watch not used while on");
    } else {
        CHECK(r1_tw_available() == 0 && n_vm_avail == 1, "off: CE's vm_watch decides (not initialised: 0)");
        CHECK(arm(0x10000, 0x1000, &un) == 0 && un == 1 && n_vm_arm == 1, "off: arm goes to vm_watch_arm");
    }
    VirtualFree(watched, 0, MEM_RELEASE);

    /* 3. RSX_TEXCSUM_EXACT: every one-byte change anywhere in the span changes CE's hash; OLD's
     * sparse sum misses most of them. */
    {
        enum { N = 16384 + 37 };
        static u8 buf[N];
        for (u32 i = 0; i < N; i++) buf[i] = (u8)(i * 2654435761u >> 13);
        const u64 h0 = eng_bytes_hash(buf, N);
        const u32 s0 = old_sparse(buf, N);
        u32 missed = 0, sparse_missed = 0;
        for (u32 i = 0; i < N; i++) {
            buf[i] ^= (u8)(1u << (i & 7));
            if (eng_bytes_hash(buf, N) == h0) missed++;
            if (old_sparse(buf, N) == s0) sparse_missed++;
            buf[i] ^= (u8)(1u << (i & 7));
        }
        CHECK(missed == 0, "exact hash missed %u one-byte changes", missed);
        CHECK(sparse_missed > N / 2, "sparse control only missed %u", sparse_missed);
        for (u32 span = 1; span < 200; span++)
            for (u32 i = 0; i < span; i++) {
                const u64 a = eng_bytes_hash(buf, span);
                buf[i] ^= 0x80;
                CHECK(eng_bytes_hash(buf, span) != a, "span %u byte %u", span, i);
                buf[i] ^= 0x80;
            }
    }

    /* 4. Pins on the generated engine. */
    char* de = slurp(argv[2]);
    CHECK(de != NULL, "cannot read %s", argv[2]);
    if (de) {
        CHECK(strstr(de, "#else\nstatic u64 eng_bytes_hash(const u8* src, u32 span)\n{\n" ENG_BYTES_HASH_BODY "}\n#endif") != NULL,
              "eng_bytes_hash differs from the tested copy");
        const char* inc = strstr(de, "r1_texwatch.h\"\nint g_eng_tex_watch = -1;");
        const char* on = strstr(de, "\nstatic int eng_tex_watch_on(void)\n{");
        const char* av = on ? strstr(on, "(s_guest_watch ? 1 : 0) : (r1_tw_available() ? 1 : 0);") : NULL;
        const char* armf = strstr(de, "\nstatic int eng_tex_watch_arm(u32 location, u32 offset, u32 span, u64* stamp)\n{");
        const char* armc = armf ? strstr(armf, "    *stamp = r1_tw_arm(ea, span, &unwatched);") : NULL;
        const char* armr = armc ? strstr(armc, "    return unwatched == 0;\n}") : NULL;
        const char* pg = strstr(de, "    return g_rsx_tex_pages && !s_guest_reader && !r1_tw_mode();");
        CHECK(inc && on && inc < on, "include missing or after eng_tex_watch_on");
        CHECK(av && armf && av < armf, "availability hook missing");
        CHECK(armc && armr && armr - armc < 200, "arm hook missing");
        CHECK(pg != NULL, "open-pages path not switched off");
        CHECK(!strstr(de, "vm_watch_available() ? 1 : 0") && !strstr(de, "*stamp = vm_watch_arm("), "CE watch call left");
        /* the slot: once per frame, armed before the full-span hash, re-upload on change */
        const char* slot = strstr(de, "\nstatic u32 eng_texture_slot(u32 location, u32 offset, u32 fmt, u32 w, u32 h,");
        const char* once = slot ? strstr(slot, "if (e->handle && e->last_hash_frame != g.frames) {") : NULL;
        const char* skip = once ? strstr(once, "if (watched && e->watched && st == e->watch_stamp) need_hash = 0;") : NULL;
        const char* hash = skip ? strstr(skip, "need_hash ? eng_texture_content_hash(location, offset, span, &readable) : 0;") : NULL;
        const char* cmp = hash ? strstr(hash, "if (need_hash && readable && hash != e->content_hash) {") : NULL;
        const char* mk = cmp ? strstr(cmp, "if (eng_tex_watch_on()) { u64 st = 0; e.watched = (u32)eng_tex_watch_arm(location, offset, span, &st); e.watch_stamp = st; }") : NULL;
        const char* mkh = mk ? strstr(mk, "e.content_hash = eng_texture_content_hash(location, offset, span, &readable);") : NULL;
        CHECK(once && skip && hash && cmp, "slot check order changed");
        CHECK(mk && mkh, "new entry not armed before its hash");
        CHECK(strstr(de, "    return eng_bytes_hash(src, span);\n}") != NULL, "content hash not the full span");
        free(de);
    }

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_texwatch: ok (on=%d)\n", expect_on);
    return 0;
}
