#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>
// Reuse each runtime's synthetic VM and inert observer/coherence hooks.
#define main unused_list_test_main
#include "tests/test_mfc_resume_elements.c"
#undef main

static spu_context ctx;
static uint8_t expected_guest[sizeof memory], expected_ls[SPU_LS_SIZE];
uint32_t ppu_vm_size = sizeof memory;

int main(void)
{
    spu_context_init(&ctx, 0);
    _setmode(_fileno(stdout), _O_BINARY);
    for (unsigned i = 0; i < sizeof memory; ++i)
        memory[i] = (uint8_t)(i * 37 + (i >> 8) + 13);
    memset(ctx.ls, 0xa5, SPU_LS_SIZE);
    memcpy(expected_guest, memory, sizeof memory);
    memcpy(expected_ls, ctx.ls, SPU_LS_SIZE);

    const unsigned sizes[] = {1, 2, 4, 8, 16, 128, 16384};
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; ++i) {
        unsigned n = sizes[i], ls = i == 6 ? SPU_LS_SIZE - n : 0x1000 + i * 256 - n;
        for (unsigned put = 0; put < 2; ++put) {
            unsigned ea = (put ? 0x30000 : 0x10000) + (i == 6 ? 0x10000 : 256 * (i + 1)) - n;
            if (put)
                memcpy(expected_guest + ea, expected_ls + ls, n);
            else
                memcpy(expected_ls + ls, expected_guest + ea, n);
            int rc = mfc_do_transfer(&ctx, ls, ea, n, put ? 0x20 : 0x40);
            if (rc || memcmp(ctx.ls, expected_ls, SPU_LS_SIZE) ||
                memcmp(memory, expected_guest, sizeof memory)) {
                fprintf(stderr, "%s %u failed rc=%d\n", put ? "PUT" : "GET", n, rc);
                return 1;
            }
            if (fwrite(put ? memory + ea : ctx.ls + ls, 1, n, stdout) != n)
                return 2;
        }
    }
    return 0;
}
