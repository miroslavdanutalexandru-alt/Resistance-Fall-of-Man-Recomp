#pragma once
#include "spu_raw.h"
#include "../r1_ce_writer.h"
#include <stdio.h>
#include <string.h>

static inline uint32_t spu_proxy_word(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Synchronous proxy DMA. The LS window is guest memory; only GETs contribute
 * to the contiguous program runs used when starting a raw SPU. */
static inline void spu_raw_proxy(uint8_t* memory, uint32_t base, uint32_t val,
                                 uint32_t* lo, uint32_t* hi, int* runs, unsigned slot, int trace)
{
    uint8_t* window = memory + base;
    uint32_t lsa = spu_proxy_word(window + SPU_RAW_MFC_LSA) & (SPU_RAW_PROB_OFF - 1);
    uint32_t ea = spu_proxy_word(window + SPU_RAW_MFC_EAL);
    uint32_t size = spu_proxy_word(window + SPU_RAW_MFC_SIZE_TAG) >> 16;
    uint32_t cmd = val & 0xffffu;
    if (lsa + size > SPU_RAW_PROB_OFF) size = SPU_RAW_PROB_OFF - lsa;
    if (cmd & 0x40u) {
        memcpy(window + lsa, memory + ea, size);
        int r = 0;
        while (r < *runs && hi[r] != lsa) ++r;
        if (r < *runs) hi[r] += size;
        else if (r < 8) { lo[r] = lsa; hi[r] = lsa + size; ++*runs; }
    } else if ((cmd & 0x20u) && size) {
        R1_CE_WRITE_BEGIN();
        memcpy(memory + ea, window + lsa, size);
        R1_CE_WRITE_END();
    }
    if (trace)
        fprintf(stderr, "[spu-raw] spu%u proxy cmd=0x%02X lsa=0x%05X ea=0x%08X size=0x%X\n",
                slot, cmd, lsa, ea, size);
    memset(window + SPU_RAW_MFC_CLASS_CMD, 0, 4);
}
