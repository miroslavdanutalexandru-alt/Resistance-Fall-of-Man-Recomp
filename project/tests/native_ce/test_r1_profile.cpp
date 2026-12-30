/* rfom_profile fixture: RFOM_PROFILE=1 samples a spinning thread (named "spinner") but never a sleeping one,
 * records frames and thread states, and writes every output file; without RFOM_PROFILE nothing is written.
 * argv[1] = 1 (on) / 0 (off), argv[2] = output folder */
#include "../../rfom_profile.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile LONG g_stop = 0;
static DWORD WINAPI spin(void*) { SetThreadDescription(GetCurrentThread(), L"spinner"); volatile unsigned x = 0; while (!g_stop) x = x + 1; return 0; }
static DWORD WINAPI nap(void*) { SetThreadDescription(GetCurrentThread(), L"sleeper"); while (!g_stop) Sleep(500); return 0; }

static int exists(const char* dir, const char* f)
{
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, f);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    const int on = atoi(argv[1]);
    const char* dir = argv[2];
    CreateDirectoryA(dir, NULL);
    const char* files[] = { "profile_meta.txt", "profile_threads.csv", "profile_modules.csv", "profile_frames.csv",
                            "profile_states.csv", "profile_samples.bin" };
    for (const char* f : files) { char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\%s", dir, f); DeleteFileA(p); }
    HANDLE a = CreateThread(NULL, 0, spin, NULL, 0, NULL), b = CreateThread(NULL, 0, nap, NULL, 0, NULL);
    Sleep(50);
    rfom_profile_begin(dir);
    for (int i = 0; i < 30; i++) { Sleep(10); rfom_profile_frame(); }
    rfom_profile_end();
    g_stop = 1;
    WaitForSingleObject(a, INFINITE); WaitForSingleObject(b, INFINITE);
    int fails = 0;
    if (!on) {
        for (const char* f : files) if (exists(dir, f)) { fprintf(stderr, "FAIL off wrote %s\n", f); fails++; }
        printf("%s rfom_profile off\n", fails ? "FAIL" : "PASS");
        return fails != 0;
    }
    for (const char* f : files) if (!exists(dir, f)) { fprintf(stderr, "FAIL missing %s\n", f); fails++; }
    /* thread table: idx of the spinner / sleeper */
    char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\profile_threads.csv", dir);
    int spin_idx = -1, nap_idx = -1;
    if (FILE* f = fopen(p, "r")) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            int idx = -1; if (sscanf(line, "%d,", &idx) != 1) continue;
            if (strstr(line, ",spinner,")) spin_idx = idx;
            if (strstr(line, ",sleeper,")) nap_idx = idx;
        }
        fclose(f);
    }
    if (spin_idx < 0 || nap_idx < 0) { fprintf(stderr, "FAIL thread names (spinner %d sleeper %d)\n", spin_idx, nap_idx); fails++; }
    unsigned n_spin = 0, n_nap = 0, n = 0;
    snprintf(p, sizeof p, "%s\\profile_samples.bin", dir);
    if (FILE* f = fopen(p, "rb")) {
        unsigned hdr[4] = { 0 };
        if (fread(hdr, sizeof hdr, 1, f) != 1 || hdr[0] != 0x53504652u || hdr[1] != 1 || hdr[2] != 24) {
            fprintf(stderr, "FAIL samples header\n"); fails++;
        }
        struct { unsigned long long qpc; unsigned idx, pad; unsigned long long rip; } s;
        while (fread(&s, 24, 1, f) == 1) { n++; if ((int)s.idx == spin_idx) n_spin++; if ((int)s.idx == nap_idx) n_nap++; }
        fclose(f);
    }
    /* ~300 ms at 1 kHz: the spinner runs the whole time; the sleeper and the main thread (Sleep(10) frames) only
     * wake briefly, so the suspend APC must not make them look busy */
    if (n_spin < 100) { fprintf(stderr, "FAIL spinner samples %u (of %u)\n", n_spin, n); fails++; }
    if (n_nap > 2) { fprintf(stderr, "FAIL sleeper sampled %u times\n", n_nap); fails++; }
    if (n - n_spin > 60) { fprintf(stderr, "FAIL idle threads sampled %u times\n", n - n_spin); fails++; }
    unsigned frames = 0, states = 0;
    snprintf(p, sizeof p, "%s\\profile_frames.csv", dir);
    if (FILE* f = fopen(p, "r")) { char l[128]; while (fgets(l, sizeof l, f)) frames++; fclose(f); }
    snprintf(p, sizeof p, "%s\\profile_states.csv", dir);
    if (FILE* f = fopen(p, "r")) { char l[128]; while (fgets(l, sizeof l, f)) states++; fclose(f); }
    if (frames != 31) { fprintf(stderr, "FAIL frames %u lines\n", frames); fails++; }
    if (states < 4) { fprintf(stderr, "FAIL states %u lines\n", states); fails++; }
    printf("%s rfom_profile: %u samples (spinner %u, sleeper %u), %u state rows\n", fails ? "FAIL" : "PASS", n, n_spin,
           n_nap, states - 1);
    return fails != 0;
}
