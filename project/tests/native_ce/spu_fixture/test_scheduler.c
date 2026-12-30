#include <windows.h>
#include <stdint.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef void* spu_lifted_entry_fn;
typedef void* spu_coh_watch;
#define SPURS_MAX_WID 32
#include "scheduler.inc"
#include "spurs_stop.inc"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL: %s\n", #expr); return 1; } } while (0)
static HANDLE release, ready;
static LONG entered;
#ifdef SPURS_HANDOFF_LANES_MAX
static const unsigned lanes[] = {0, 1, 2, 6, 7, 8};
#else
static const unsigned lanes[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
#endif
#define LAST_LANE lanes[ARRAYSIZE(lanes) - 1]
static DWORD WINAPI parked(void* arg)
{
    struct SpursInst* si = &s_inst[0];
    AcquireSRWLockExclusive(&si->lock);
    if (InterlockedIncrement(&entered) == ARRAYSIZE(lanes) + 1) SetEvent(ready);
    while (!si->stopping)
        SleepConditionVariableSRW(arg, &si->lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&si->lock);
    if (arg == &si->slots[LAST_LANE].wake) WaitForSingleObject(release, INFINITE);
    return 0;
}
int main(void)
{
    struct SpursInst* si = &s_inst[0];
    si->starting = 1;
    CHECK(!r1_spurs_stop_schedulers(0));
    si->starting = 0;
    si->kernel_live = 1;
#ifdef SPURS_HANDOFF_LANES_MAX
    si->nspus = 3;
    si->nhandoff = 3;
#else
    si->nspus = 6;
#endif
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    release = CreateEventW(NULL, TRUE, FALSE, NULL);
    CHECK(ready && release);
    si->coordinator = CreateThread(NULL, 0, parked, &si->wake, 0, NULL);
    CHECK(si->coordinator);
    for (unsigned j = 0; j < ARRAYSIZE(lanes); ++j) {
        unsigned i = lanes[j];
        si->slots[i].thread = CreateThread(NULL, 0, parked, &si->slots[i].wake, 0, NULL);
        CHECK(si->slots[i].thread);
    }
    CHECK(WaitForSingleObject(ready, 2000) == WAIT_OBJECT_0);
    AcquireSRWLockExclusive(&si->lock);
    si->stopping = 1;
    ReleaseSRWLockExclusive(&si->lock);
    CHECK(!r1_spurs_stop_schedulers(0) && !r1_stopped_coordinator[0]);
    AcquireSRWLockExclusive(&si->lock);
    si->stopping = 0;
    ReleaseSRWLockExclusive(&si->lock);
    CHECK(!r1_spurs_stop_schedulers(30) && si->stopping);
    CHECK(WaitForSingleObject(si->slots[LAST_LANE].thread, 0) == WAIT_TIMEOUT);
    CHECK(SetEvent(release) && r1_spurs_stop_schedulers(2000));
    CHECK(CloseHandle(si->coordinator));
    for (unsigned i = 0; i < ARRAYSIZE(lanes); ++i) CHECK(CloseHandle(si->slots[lanes[i]].thread));
    CloseHandle(ready);
    CloseHandle(release);
    return 0;
}
