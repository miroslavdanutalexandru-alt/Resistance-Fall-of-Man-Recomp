/* Native IGG::SpuBucketer (SPU job 2c35198139bb, kicked by 0x070408).
 *
 * The SPU job takes one descriptor {items EA, count} (16-byte items), sorts the
 * first min(count, 11144) items in place with a stable two-pass LSD radix sort on
 * the item's first big-endian word (pass 1: bits 0..11, pass 2: bits 12..22),
 * then PUTLs one {first item EA, item count} record per non-empty bucket
 * k = key bits 16..22 to table + k * 16. Empty buckets are not written (the PPU
 * zeroed the table first); record words 2-3 are stale local store on the SPU
 * and read by nobody (0x06FEB0 reads words 0-1), so they are left alone here.
 * bucketer_fixture checks this against the lifted job byte for byte.
 *
 * mem is guest memory (big-endian); scratch holds RFOM_BUCKETER_MAX items. */
#pragma once
#include <stdint.h>
#include <string.h>

#define RFOM_BUCKETER_MAX 11144u

static inline uint32_t rfom_bk_be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline void rfom_bk_st32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static inline void rfom_bucketer_run(uint8_t* mem, uint32_t desc_ea, uint32_t table_ea, uint8_t* scratch)
{
    const uint32_t items_ea = rfom_bk_be32(mem + desc_ea);
    uint32_t n = rfom_bk_be32(mem + desc_ea + 4);
    if (n > RFOM_BUCKETER_MAX) n = RFOM_BUCKETER_MAX;
    uint8_t* items = mem + items_ea;
    static const unsigned shift[2] = { 0, 12 }, mask[2] = { 0xFFF, 0x7FF };
    uint8_t* src = items;
    uint8_t* dst = scratch;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t off[4096];
        memset(off, 0, sizeof off);
        for (uint32_t i = 0; i < n; i++) off[(rfom_bk_be32(src + i * 16) >> shift[pass]) & mask[pass]]++;
        uint32_t sum = 0;
        for (unsigned d = 0; d <= mask[pass]; d++) { const uint32_t c = off[d]; off[d] = sum; sum += c; }
        for (uint32_t i = 0; i < n; i++)
            memcpy(dst + off[(rfom_bk_be32(src + i * 16) >> shift[pass]) & mask[pass]]++ * 16, src + i * 16, 16);
        uint8_t* t = src; src = dst; dst = t;
    }
    /* Two passes: the sorted items are back in place. */
    uint32_t cnt[128];
    memset(cnt, 0, sizeof cnt);
    for (uint32_t i = 0; i < n; i++) cnt[(rfom_bk_be32(items + i * 16) >> 16) & 0x7F]++;
    uint32_t start = 0;
    for (unsigned k = 0; k < 128; k++) {
        if (!cnt[k]) continue;
        rfom_bk_st32(mem + table_ea + k * 16, items_ea + start * 16);
        rfom_bk_st32(mem + table_ea + k * 16 + 4, cnt[k]);
        start += cnt[k];
    }
}
