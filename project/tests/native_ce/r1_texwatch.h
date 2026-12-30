/* C11: OLD RSX_TEX_WRITEWATCH (rsx_d3d12_backend.c texwatch_mode / tw_poll, default 1).
 * The guest VM is reserved with MEM_WRITE_WATCH (main.cpp alloc_guest_vm); the draw engine's
 * "did the texture's bytes change" stamp comes from GetWriteWatch generations instead of a full
 * hash of every cached texture every frame. A range the watch cannot answer (large-page window,
 * no watch on the reservation) is unwatched and the engine hashes it as before.
 * RSX_TEX_WRITEWATCH=0 (or CE's RSX_TEX_WATCH=0): hash only. 2: also hash and log a missed write
 * (CE's RSX_TEX_WATCH_CHECK). */
#ifndef R1_TEXWATCH_H
#define R1_TEXWATCH_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int      r1_tw_parse(const char* writewatch, const char* ce_watch);
int      r1_tw_mode(void);
int      r1_tw_available(void);
uint64_t r1_tw_arm(uint32_t ea, uint32_t len, uint32_t* unwatched);
#ifdef __cplusplus
}
#endif
#endif
