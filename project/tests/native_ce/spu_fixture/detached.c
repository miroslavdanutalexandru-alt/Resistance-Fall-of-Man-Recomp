#include "detached.h"
#include <stdio.h>

static SRWLOCK lock = SRWLOCK_INIT;
static BOOL closing;
static HANDLE workers[256];

BOOL r1_spawn_detached(SIZE_T stack, LPTHREAD_START_ROUTINE entry, void* arg, DWORD flags)
{
    BOOL started = FALSE;
    AcquireSRWLockExclusive(&lock);
    for (unsigned i = 0; !closing && i < ARRAYSIZE(workers); ++i) {
        if (workers[i]) {
            if (WaitForSingleObject(workers[i], 0) != WAIT_OBJECT_0) continue;
            CloseHandle(workers[i]);
        }
        workers[i] = CreateThread(NULL, stack, entry, arg, flags, NULL);
        started = workers[i] != NULL;
        break;
    }
    ReleaseSRWLockExclusive(&lock);
    return started;
}

BOOL r1_close_detached(void)
{
    if (!TryAcquireSRWLockExclusive(&lock)) return FALSE;
    closing = TRUE;
    ReleaseSRWLockExclusive(&lock);
    return TRUE;
}

/* Single controller. After close no submitter can mutate the handle table.
 * Never wait with the admission lock held: a worker may itself try to spawn. */
BOOL r1_join_detached(DWORD budget)
{
    if (!closing || budget == INFINITE) return FALSE;
    ULONGLONG start = GetTickCount64();
    for (unsigned i = 0; i < ARRAYSIZE(workers); ++i) {
        if (!workers[i]) continue;
        ULONGLONG elapsed = GetTickCount64() - start;
        DWORD wait = WaitForSingleObject(workers[i], elapsed >= budget ? 0 : budget - (DWORD)elapsed);
        if (wait != WAIT_OBJECT_0) {
            fprintf(stderr, "[SPU] detached host=%lu wait=%lu\n", GetThreadId(workers[i]), wait);
            return FALSE;
        }
        CloseHandle(workers[i]);
        workers[i] = NULL;
    }
    return TRUE;
}
