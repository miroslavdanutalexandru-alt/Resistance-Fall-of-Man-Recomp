/* R1 audio lane boost (OLD port, cellSpurs.c spurs_audio_lane_prio). Fall of
 * Man mixes sound in two halves: the SCREAM tick on a PPU thread kicks its SPU
 * sound list (wid 5, SPU 2 only) and mixes the next cellAudio blocks only after
 * that list finishes. When every CPU is busy (low fps) the normal-priority lane
 * holding the list loses whole time slices, the ~37 ms the game keeps queued
 * runs out and the sound cuts out. The lane is raised while it runs the sound
 * workload and restored for every other list. PORT_AUDIO_SPU_BOOST: 1 (default)
 * = above normal, 2 = highest, 0 = off; PORT_AUDIO_SPU_WID picks the workload. */
#define R1_LANE_PRIO_UNSET 0x7FFF
int ps3_host_prio_boost(void);
static void r1_audio_lane_prio(int* cur, u32 wid)
{
#ifdef _WIN32
    static volatile int lvl = -1, awid = 5;
    if (lvl < 0) {
        const char* e = getenv("PORT_AUDIO_SPU_BOOST");
        int v = e && *e ? atoi(e) : 1;
        const char* w = getenv("PORT_AUDIO_SPU_WID");
        if (w && *w) awid = atoi(w);
        if (!ps3_host_prio_boost()) v = 0;
        lvl = v <= 0 ? 0 : v >= 2 ? 2 : 1;
        fprintf(stderr, "[audio] sound SPU lane boost: %s (wid %d; PORT_AUDIO_SPU_BOOST)\n",
                lvl == 2 ? "highest" : lvl == 1 ? "above normal" : "off", awid);
    }
    if (!lvl) return;
    const int want = (int)wid == awid
        ? (lvl == 2 ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_ABOVE_NORMAL)
        : R1_LANE_PRIO_UNSET;
    if (*cur == R1_LANE_PRIO_UNSET) {
        if (want == R1_LANE_PRIO_UNSET) return;
        const int base = GetThreadPriority(GetCurrentThread());
        if (base == THREAD_PRIORITY_ERROR_RETURN || base >= want) return;
        if (SetThreadPriority(GetCurrentThread(), want)) *cur = base;   /* *cur keeps the lane's own level */
    } else if (want == R1_LANE_PRIO_UNSET) {
        SetThreadPriority(GetCurrentThread(), *cur);
        *cur = R1_LANE_PRIO_UNSET;
    }
#else
    (void)cur; (void)wid;
#endif
}
