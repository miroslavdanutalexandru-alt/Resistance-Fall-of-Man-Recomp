/* rfom_profile: in-process whole-frame profiler for the scripted benchmark (RFOM_PROFILE=1, off by default).
 * No admin rights, no external tools: see rfom_profile.cpp. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* measurement start: starts the sampler when RFOM_PROFILE=1; dir = the benchmark run folder for the output */
void rfom_profile_begin(const char* dir);
/* once per game frame (rfx_frame_tick) while measuring */
void rfom_profile_frame(void);
/* measurement end: stops the sampler and writes profile_*.csv / profile_samples.bin into the run folder */
void rfom_profile_end(void);
#ifdef __cplusplus
}
#endif
