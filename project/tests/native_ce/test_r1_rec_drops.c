/* D10: r1_rec_drops.h logic + the hook in the generated rsx_vulkan_encode.inc (argv[1]). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r1_rec_drops.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static unsigned lines(FILE* f)
{
    char b[512]; unsigned n = 0;
    rewind(f);
    while (fgets(b, sizeof b, f)) n++;
    return n;
}

int main(int argc, char** argv)
{
    CHECK(r1_rd_parse(NULL) == 1);
    CHECK(r1_rd_parse("1") == 1);
    CHECK(r1_rd_parse("0") == 0);
    if (argc > 2 && !strcmp(argv[2], "off")) CHECK(r1_rd_parse(getenv("RSX_REC_DROPS")) == 0);

    FILE* log = tmpfile();
    r1_rd_state s = { 0 };
    r1_rd_note(&s, 0, 100, 8192, 0, log);              /* clean submit: nothing */
    CHECK(lines(log) == 0 && s.total == 0 && s.peak == 100);
    fseek(log, 0, SEEK_END);
    r1_rd_note(&s, 5, 8192, 8192, 10, log);            /* first drop: logged */
    fseek(log, 0, SEEK_END);
    r1_rd_note(&s, 9, 8192, 8192, 500, log);           /* within 1 s: held back */
    fseek(log, 0, SEEK_END);
    r1_rd_note(&s, 9, 10, 8192, 600, log);             /* no new drops */
    fseek(log, 0, SEEK_END);
    r1_rd_note(&s, 12, 8192, 8192, 1100, log);         /* 1 s later: logged, carries the held 4 */
    CHECK(lines(log) == 2);
    CHECK(s.total == 12 && s.submits_hit == 3 && s.peak == 8192 && s.since_warn == 0);
    {
        char b[512] = { 0 }; rewind(log); fgets(b, sizeof b, log); fgets(b, sizeof b, log);
        CHECK(strstr(b, "7 records dropped") && strstr(b, "12 in 3 submits"));
    }
    fseek(log, 0, SEEK_END);
    r1_rd_exit(&s, 8192, log);
    {
        char b[512] = { 0 }, last[512] = { 0 }; rewind(log);
        while (fgets(b, sizeof b, log)) strcpy(last, b);
        CHECK(strstr(last, "records dropped: 12 in 3 submits; peak 8192"));
    }
    fclose(log);

    if (argc > 1) {
        FILE* f = fopen(argv[1], "rb");
        CHECK(f != NULL);
        if (f) {
            static char src[8 << 20]; size_t n = fread(src, 1, sizeof src - 1, f); src[n] = 0; fclose(f);
            const char* hook = strstr(src, "r1_rd_submit(s_dropped, s_rec_count);");
            const char* sub = strstr(src, "static void eng_submit(u32 present_surface, int wait)");
            const char* reset = sub ? strstr(sub, "s_rec_count = 0;") : NULL;
            CHECK(strstr(src, "#define R1_RD_ENGINE"));
            CHECK(hook && sub && reset && sub < hook && hook < reset);   /* before the records are cleared */
        }
    }
    if (fails) return 1;
    puts("r1_rec_drops ok");
    return 0;
}
