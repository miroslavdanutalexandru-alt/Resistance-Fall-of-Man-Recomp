/* Single reset controller, after closing and draining guest SPURS APIs.
 * Keep all handles and watches until the separate service/VM barrier. */
static HANDLE r1_stopped_coordinator[MAX_SPURS_INST];
int r1_spurs_stop_schedulers(DWORD budget)
{
    HANDLE workers[MAX_SPURS_INST * 13];
    _Static_assert(MAX_SPURS_INST * 13 <= MAXIMUM_WAIT_OBJECTS, "wait set too large");
    if (budget == INFINITE) return 0;
    const ULONGLONG start = GetTickCount64();
    DWORD count = 0;
    for (unsigned i = 0; i < MAX_SPURS_INST; ++i) {
        struct SpursInst* si = &s_inst[i];
        while (!TryAcquireSRWLockExclusive(&si->lock)) {
            if (GetTickCount64() - start >= budget) return 0;
            Sleep(1);
        }
        if (si->starting || (si->stopping && (!r1_stopped_coordinator[i] ||
                r1_stopped_coordinator[i] != si->coordinator)) ||
                (si->kernel_live && (!si->coordinator || !si->nspus || si->nspus > 6))) {
            ReleaseSRWLockExclusive(&si->lock);
            return 0;
        }
        if (si->kernel_live) {
            workers[count++] = si->coordinator;
#ifdef SPURS_HANDOFF_LANES_MAX
            if (si->nhandoff > SPURS_HANDOFF_LANES_MAX) {
                ReleaseSRWLockExclusive(&si->lock);
                return 0;
            }
            for (unsigned lane = 0; lane < 6 + si->nhandoff; ++lane) {
                if (lane >= si->nspus && lane < 6) continue;
#else
            for (unsigned lane = 0; lane < 2 * si->nspus; ++lane) {
#endif
                HANDLE thread = si->slots[lane].thread;
                if (!thread) {
                    ReleaseSRWLockExclusive(&si->lock);
                    return 0;
                }
                workers[count++] = thread;
            }
            r1_stopped_coordinator[i] = si->coordinator;
            si->stopping = 1;
            spurs_wake_all(si);
        }
        ReleaseSRWLockExclusive(&si->lock);
    }
    const ULONGLONG elapsed = GetTickCount64() - start;
    const DWORD left = elapsed < budget ? budget - (DWORD)elapsed : 0;
    return !count || WaitForMultipleObjects(count, workers, TRUE, left) == WAIT_OBJECT_0;
}
