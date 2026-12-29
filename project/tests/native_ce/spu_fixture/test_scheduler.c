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
static DWORD WINAPI parked(void* arg)
{
    struct SpursInst* si = &s_inst[0];
    AcquireSRWLockExclusive(&si->lock);
    if (InterlockedIncrement(&entered) == 13) SetEvent(ready);
    while (!si->stopping)
        SleepConditionVariableSRW(arg, &si->lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&si->lock);
    if (arg == &si->slots[11].wake) WaitForSingleObject(release, INFINITE);
    return 0;
}
int main(void)
{
    struct SpursInst* si = &s_inst[0];
    si->starting = 1;
    CHECK(!r1_spurs_stop_schedulers(0));
    si->starting = 0;
    si->kernel_live = 1;
    si->nspus = 6;
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    release = CreateEventW(NULL, TRUE, FALSE, NULL);
    CHECK(ready && release);
    si->coordinator = CreateThread(NULL, 0, parked, &si->wake, 0, NULL);
    CHECK(si->coordinator);
    for (unsigned i = 0; i < 12; ++i) {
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
    CHECK(WaitForSingleObject(si->slots[11].thread, 0) == WAIT_TIMEOUT);
    CHECK(SetEvent(release) && r1_spurs_stop_schedulers(2000));
    CHECK(CloseHandle(si->coordinator));
    for (unsigned i = 0; i < 12; ++i) CHECK(CloseHandle(si->slots[i].thread));
    CloseHandle(ready);
    CloseHandle(release);
    return 0;
}
