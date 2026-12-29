#pragma once
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint64_t epoch, id; } r1_ppu_ticket;
uint64_t r1_ppu_begin(void);
int r1_ppu_stop(uint64_t epoch);
int r1_ppu_drain(uint64_t epoch, DWORD timeout);
r1_ppu_ticket r1_ppu_reserve(uint32_t entry);
void r1_ppu_cancel(r1_ppu_ticket ticket);
int r1_ppu_bind(r1_ppu_ticket ticket);
HANDLE r1_ppu_stop_event(void);
#ifdef __cplusplus
}
#endif
