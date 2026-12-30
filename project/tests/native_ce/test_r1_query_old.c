/* OLD R1 occlusion-report rule (r1_query_old.h). Runs CE's own hooked query block from
 * rsx_draw_engine_method (cut from the generated engine) against a mock backend, and checks the
 * walker's release ordering in the generated cellGcmSys.c that the rule relies on.
 * argv[1] = 1 (rule on) or 0 (RFOM_QUERY_OLD=0: CE measures), argv[2] = generated cellGcmSys.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define R1_QUERY_FIXTURE
#include "r1_query_old.h"

void r1q_set_be(const r1q_be* be);
void r1q_method(unsigned m, unsigned arg);
void r1q_draw(void);
void r1q_not_drawn(void);
unsigned r1q_fence_reason(void);

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails < 20) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); } fails++; } } while (0)

static unsigned n_begin, n_report, n_wait, wait_reason, n_result, last_result;
static unsigned mock_begin(void* u) { (void)u; return ++n_begin; }
static void mock_report(void* u, unsigned q, unsigned i) { (void)u; (void)q; (void)i; n_report++; }
static void mock_set(void* u, unsigned q) { (void)u; (void)q; }
static void mock_wait(void* u, unsigned r) { (void)u; n_wait++; wait_reason = r; }
void rsx_draw_engine_query_result(unsigned index, unsigned long long count) { (void)index; n_result++; last_result = (unsigned)count; }
static void reset(void) { n_begin = n_report = n_wait = wait_reason = n_result = last_result = 0; }

static char* slurp(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = (char*)malloc((size_t)n + 1);
    s[fread(s, 1, (size_t)n, f)] = 0;
    fclose(f);
    return s;
}

/* `a` before `b` before `c`, all after `from`. */
static int in_order(const char* src, const char* from, const char* a, const char* b, const char* c)
{
    const char* p = strstr(src, from);
    const char* pa = p ? strstr(p, a) : 0;
    const char* pb = pa ? strstr(pa, b) : 0;
    return pb && strstr(pb, c) != 0;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    const int on = atoi(argv[1]);
    CHECK(r1_query_old() == on, "RFOM_QUERY_OLD gives %d, expected %d", r1_query_old(), on);

    const r1q_be be = { 0, mock_begin, mock_report, mock_set, mock_wait };
    r1q_set_be(&be);

    /* R1's frame: CLEAR_REPORT_VALUE(ZPASS), a drawn object, GET_REPORT(ZPASS) into its main-memory
     * report area, then the back-end release the main thread waits on. */
    reset();
    r1q_method(0x17C8u, 1u);
    r1q_draw();
    r1q_method(0x1800u, (1u << 24) | 0x1000u);
    r1q_method(0x1D70u, 0u);
    if (on) {
        CHECK(n_begin == 0 && n_report == 0, "rule on still opened %u / reported %u queries", n_begin, n_report);
        CHECK(n_wait == 0, "rule on: 0x1D70 still waited for the GPU %u times", n_wait);
    } else {
        CHECK(n_begin == 1 && n_report == 1, "CE: query begin %u report %u", n_begin, n_report);
        CHECK(n_wait == 1 && wait_reason == r1q_fence_reason(), "CE: 0x1D70 waits %u (reason %u)", n_wait, wait_reason);
    }
    /* A second release with nothing measured in between never waits. */
    reset();
    r1q_method(0x1D70u, 0u);
    CHECK(n_wait == 0, "release without a new query waited %u times", n_wait);

    /* A query whose draw never reached the backend reports "visible" in CE; with the rule on there
     * is no query at all (the walker's 0xFFFF stands). */
    reset();
    r1q_method(0x17C8u, 1u);
    r1q_not_drawn();
    r1q_method(0x1800u, (1u << 24) | 0x1010u);
    r1q_method(0x1D70u, 0u);
    CHECK(n_wait == 0, "undrawn query waited %u times", n_wait);
    if (on) CHECK(n_result == 0, "rule on: %u host results", n_result);
    else CHECK(n_result == 1 && last_result == 0xFFFFu, "CE: undrawn query result %u = 0x%X", n_result, last_result);

    /* What the guest reads does not depend on the rule: the walker answers a main-memory ZPASS
     * report with 0xFFFF itself, and both releases publish `get` and the label without a GPU wait
     * other than the report-copy flush (which syncs only measured queries). */
    char* src = slurp(argv[2]);
    CHECK(src != 0, "cannot read %s", argv[2]);
    if (src) {
        CHECK(in_order(src, "if (s_report_dma == 0xFEED0001u || s_report_dma == 0xBAD68000u) {",
                       "const u32 val = (v >> 24) == 1u ? 0xFFFFu : 0u;", "vm_write32(rea + 8u, val);",
                       "rsx_write_notify(rea, 16u);"),
              "main-memory GET_REPORT no longer writes 0xFFFF at walker time");
        CHECK(in_order(src, "if (m == 0x1D70u || m == 0x1D74u) gcm_report_copies_flush();",
                       "vm_write32(GCM_CONTROL_GUEST_ADDR + 4, end_off);", "rsx_process_method(st, m, v);",
                       "g_gcm_label_write_hook();"),
              "NV4097 release: copies, get, label order changed");
        CHECK(in_order(src, "(method == 0x64u || method == 0x68u || method == 0x6Cu)",
                       "gcm_report_copies_flush();", "vm_write32(GCM_CONTROL_GUEST_ADDR + 4, s_fifo_getoff + 4 + (i + 1) * 4);",
                       "vm_write32(la, v);"),
              "NV406E release: copies, get, label order changed");
        free(src);
    }

    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_query_old (%s): ok\n", on ? "on" : "off");
    return 0;
}
