/* V23: RSX_START_BACKGROUND first-character rule (OLD) in the CE Vulkan window. argv[1] = generated engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "r1_start_bg.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)

/* OLD rsx_d3d12_backend.c 2200-2201 */
static int old_start_bg(const char* sbg) { return sbg && (sbg[0] == '1' || sbg[0] == '2'); }

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    static const char* vals[] = { NULL, "", "0", "1", "2", "3", "10", "1x", "2 ", "21", " 1", "on", "yes", "-1" };
    for (unsigned i = 0; i < sizeof vals / sizeof vals[0]; i++)
        CHECK(r1_start_bg(vals[i]) == old_start_bg(vals[i]), "value %s", vals[i] ? vals[i] : "(null)");
    CHECK(r1_start_bg("2") && r1_start_bg("1") && !r1_start_bg("0") && !r1_start_bg(NULL), "anchors");

    FILE* f = fopen(argv[1], "rb");
    CHECK(f != NULL, "read %s", argv[1]);
    if (f) {
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        char* s = (char*)malloc((size_t)n + 1);
        if (s && fread(s, 1, (size_t)n, f) == (size_t)n) {
            s[n] = 0;
            const char* fn = strstr(s, "static HWND eng_create_window(u32 width, u32 height, const char* title)");
            const char* inc = strstr(s, "r1_start_bg.h\"");
            const char* use = fn ? strstr(fn, "const DWORD visible = r1_start_bg(background) ? 0 : WS_VISIBLE;") : NULL;
            const char* cw = fn ? strstr(fn, "CreateWindowExA(") : NULL;
            CHECK(fn && inc && inc < fn, "include before eng_create_window");
            CHECK(use && cw && use < cw, "hook in eng_create_window before CreateWindowExA");
            CHECK(!strstr(s, "background && !strcmp(background, \"1\")"), "old exact-\"1\" test gone");
        }
        free(s);
        fclose(f);
    }
    if (fails) { fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    printf("r1_start_bg ok\n");
    return 0;
}
