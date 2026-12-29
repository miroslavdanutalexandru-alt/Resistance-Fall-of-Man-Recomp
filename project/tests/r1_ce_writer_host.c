#include "spu_context.h"

/* No title, scheduler, or display. DMA, lock lines and reservations are real. */
static uint8_t guest[0x40000];
uint8_t* vm_base = guest;
uint32_t ppu_vm_size = sizeof guest;
uint32_t g_barrier_sync_watch;
uint32_t g_spu_image_src_ea, g_spu_image_ls_start, g_spu_image_span;
uint32_t g_ydkj_spurs_ctx_ea, g_ydkj_real_spurs_ea, g_ydkj_real_taskset_ea, g_ydkj_real_taskid;
void (*g_spurs_kernel_hook)(uint32_t);
volatile int g_ps3_host_paused;
char* rsx_getenv(const char* key) { return NULL; }
int ps3_host_nospin(void) { return 0; }
int spu_raw_stop_requested(const spu_context* ctx) { return 0; }
unsigned cellGcm_flip_request_count(void) { return 0; }
unsigned long long ps3_ms_now(void) { return 0; }
int spurs_pm_should_yield(uint32_t ea, uint32_t wid, uint32_t sn, int busy) { return 0; }
void spu_thread_publish_ctx(uint32_t tid, void* ctx) {}
void spurs_ef_set_from_spu(uint32_t ea, uint16_t bits) {}
void ydkj_wake_all_event_flags(void) {}
void spurs_pm_build_context(spu_context* c, uint32_t a, uint32_t b, uint32_t d) {}
