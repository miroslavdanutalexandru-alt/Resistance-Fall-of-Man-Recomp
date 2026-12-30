/* OLD R1 occlusion-report rule (ResistancePort ps3recomp/libs/video/cellGcmSys.c GET_REPORT):
 * a ZPASS report is never measured -- the walker writes "visible" (0xFFFF) at once, and the
 * NV4097 0x1D70 back-end release that follows it waits for nothing. R1 sets its report DMA to
 * main memory (0xFEED0001), where CE's walker also writes 0xFFFF at once, so CE's measured
 * counts only reach the local report array R1 never reads, while every 0x1D70 after a measured
 * query blocks the walker in submit_and_wait(RSX_BE_FLUSH_QUERY_FENCE). With this rule on
 * (default) the draw engine opens no Vulkan query: no count, no readback, no fence wait, and
 * the guest still reads exactly what it read before. RFOM_QUERY_OLD=0 measures again (CE). */
#ifndef R1_QUERY_OLD_H
#define R1_QUERY_OLD_H
#include <stdlib.h>

static int r1_query_old(void)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("RFOM_QUERY_OLD");
        on = !(e && e[0] == '0' && !e[1]);
    }
    return on;
}

#ifdef R1_QUERY_FIXTURE
/* test_r1_query_old: the backend calls CE's query block (cut from the generated engine) makes. */
typedef struct {
    void* user;
    unsigned (*query_begin)(void* user);
    void (*query_report)(void* user, unsigned query, unsigned report_index);
    void (*query_set)(void* user, unsigned query);
    void (*submit_and_wait)(void* user, unsigned reason);
} r1q_be;
#endif

#endif
