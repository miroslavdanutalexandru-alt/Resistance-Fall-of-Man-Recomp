/*
 * port_ppu_sample -- PORT_PPU_SAMPLE=1: where the game's main PPU thread spends its time.
 *
 * Off by default. With PORT_PPU_SAMPLE unset (or 0) the only cost is the one
 * branch in port_ppu_sample_frame() below, once per game frame (the env is read
 * once); no thread is started, nothing is allocated and nothing is logged.
 *
 * On: a sampler thread stops the frame-loop thread every PORT_PPU_SAMPLE_US
 * (1000) us for GetThreadContext + a copy of at most 4 KB of its stack, and
 * counts the RIP: a lifted guest function (func_XXXXXXXX / spu_XXXXX, from the
 * port's function_table and SPU registry) or a host function (DbgHelp / PDB,
 * else module+RVA). Host samples are also charged to the nearest guest return
 * address on the stack, so "blocked in sys_lwcond_wait" is pinned on the game
 * function that waited. Samples while the game is paused are not counted.
 * At exit: the top 50 by self time and the top 50 by guest attribution in
 * logs\run.log ([ppu-sample] lines), and every PORT_PPU_SAMPLE_SEC (30) s a
 * one-line top 5 of that window plus logs\ppu_sample_<exe>.txt (cumulative top
 * 50, rewritten, so a run that ends without a clean exit keeps its data).
 *
 * Shared design with port_hitchcatch (identical R1 / R2 / R3 sources): the
 * target is stopped only for GetThreadContext + the stack copy, and nothing
 * between SuspendThread and ResumeThread allocates, locks or prints.
 * Porting to R2 / R3: copy port_ppu_sample.{h,cpp} unchanged, add the .cpp to
 * the game target, and call port_ppu_sample_frame() next to the port's
 * port_hitchcatch_frame() call in its frame loop.
 */
#ifndef PORT_PPU_SAMPLE_H
#define PORT_PPU_SAMPLE_H

#ifdef __cplusplus
extern "C" {
#endif

/* 0: env not read yet, 1: on, -1: off. Only the frame hook writes it. */
extern volatile int g_port_ppu_sample_state;

void port_ppu_sample_frame_slow(void);

/* Once per game frame, on the game's frame-loop thread (the thread that is sampled). */
static __inline void port_ppu_sample_frame(void)
{
    if (g_port_ppu_sample_state == 0) port_ppu_sample_frame_slow();
}

/* Writes the cumulative report (top `top` of each list) to f; tests and the exit paths. */
void port_ppu_sample_report(void* file, int top);

#ifdef __cplusplus
}
#endif
#endif
