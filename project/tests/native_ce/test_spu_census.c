/* S5: ce_spu_census.h, the R1_SPU_INTERP_CENSUS interpreter-entry table. Args: none = on, "off" = unset. */
#include <windows.h>
#include "ce_spu_census.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int s_hooks;
static void (*s_hook)(void);
void ps3_exit_hook_register(void (*fn)(void)) { s_hooks++; s_hook = fn; }

static char s_text[1 << 16];
static const char* report(void)
{
    FILE* f = tmpfile();
    r1_census_report(f);
    rewind(f);
    const size_t n = fread(s_text, 1, sizeof s_text - 1, f);
    s_text[n] = 0;
    fclose(f);
    return s_text;
}

static void run(int img, uint32_t pc, int steps)
{
    r1_census_enter(img, pc);
    for (int i = 0; i < steps; i++) r1_census_step();
}

static DWORD WINAPI worker(LPVOID p)
{
    const int t = (int)(intptr_t)p;
    for (int i = 0; i < 100; i++) {
        run(100 + t, 0x4000u + 4u * (uint32_t)i, 3);
        run(7, 0x2AA0u, 1);   /* every thread claims the same entry */
    }
    return 0;
}

static int same_key(long long key)
{
    int n = 0;
    for (int i = 0; i < R1_CENSUS_N; i++) n += s_r1_census[i].key == key;
    return n;
}

int main(int argc, char** argv)
{
    if (argc > 1 && !strcmp(argv[1], "off")) {
        CHECK(r1_census_on() == 0);
        CHECK(r1_census_on() == 0);
        CHECK(s_hooks == 0);
        return fails ? 1 : 0;
    }
    CHECK(r1_census_on() == 1);
    CHECK(r1_census_on() == 1);
    CHECK(s_hooks == 1 && s_hook == r1_census_exit);

    /* steps go to the thread's last entry; the pc's low bits and the LS wrap are dropped like CE's key */
    r1_census_step();
    run(5, 0x1234u, 3);
    run(5, 0x41237u, 2);
    run(-1, 0x100u, 9);
    run(6, 0x1234u, 1);
    const char* r = report();
    CHECK(strstr(r, "[spu-census] 3 interpreter entries, 4 calls, 15 steps\n") != NULL);
    const char* a = strstr(r, "img=-1 ls=0x00100 calls=1 steps=9 (60.0%)");
    const char* b = strstr(r, "img=5 ls=0x01234 calls=2 steps=5 (33.3%)");
    const char* c = strstr(r, "img=6 ls=0x01234 calls=1 steps=1 (6.7%)");
    CHECK(a && b && c && a < b && b < c);
    CHECK(!strstr(r, "past the"));

    /* concurrent claims: each entry gets one slot */
    HANDLE h[4];
    for (int t = 0; t < 4; t++) h[t] = CreateThread(NULL, 0, worker, (LPVOID)(intptr_t)t, 0, NULL);
    WaitForMultipleObjects(4, h, TRUE, INFINITE);
    for (int t = 0; t < 4; t++) CloseHandle(h[t]);
    CHECK(same_key((long long)((7ull << 32) | 0x2AA0u | 1u)) == 1);
    for (int t = 0; t < 4; t++)
        for (int i = 0; i < 100; i++) {
            const long long key = (long long)(((uint64_t)(100 + t) << 32) | (0x4000u + 4u * (uint32_t)i) | 1u);
            CHECK(same_key(key) == 1);
        }
    r = report();
    CHECK(strstr(r, "[spu-census] 404 interpreter entries, ") != NULL);
    CHECK(strstr(r, "img=7 ls=0x02AA0 calls=") != NULL);

    /* a full table counts the calls it could not place and stops crediting steps */
    for (uint32_t i = 0; i < 700; i++) run(9, 4u * i, 1);
    CHECK(s_r1_census_lost == 80);
    CHECK(s_r1_census_cur == NULL);
    r = report();
    CHECK(strstr(r, "[spu-census] 1024 interpreter entries, ") != NULL);
    CHECK(strstr(r, ", 80 calls past the 1024-entry table\n") != NULL);
    int rows = 0;
    for (const char* p = r; (p = strstr(p, "[spu-census]   img=")) != NULL; p++) rows++;
    CHECK(rows == R1_CENSUS_TOP);
    return fails ? 1 : 0;
}
