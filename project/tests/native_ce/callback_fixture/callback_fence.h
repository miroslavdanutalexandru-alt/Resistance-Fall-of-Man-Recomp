#pragma once

#include <windows.h>
#include <stdint.h>

enum callback_source { CB_AUDIO, CB_SYSUTIL, CB_TIMER, CB_SOURCE_COUNT };
enum callback_result { CB_INVALID, CB_TIMEOUT, CB_DRAINED, CB_WAIT_FAILED };
enum { CB_CAPACITY = 256 };

typedef struct callback_ticket {
    uint64_t epoch, serial;
    unsigned slot;
} callback_ticket;

typedef struct callback_work {
    uint64_t serial;
    DWORD tid;
    enum callback_source source;
    uint32_t tag; /* port/block, OPD or timer ID */
} callback_work;

/* Zero-initialize once in stable host storage; never copy or reset on handoff.
 * Only the controller calls begin, close and drain, in that order. */
typedef struct callback_fence {
    SRWLOCK lock;
    CONDITION_VARIABLE changed;
    uint64_t epoch, serial;
    unsigned active;
    BOOL open, closing;
    callback_work work[CB_CAPACITY];
} callback_fence;

typedef struct callback_report {
    DWORD error;
    unsigned count;
    callback_work live[CB_CAPACITY];
} callback_report;

static inline BOOL callback_begin(callback_fence* f, uint64_t epoch)
{
    AcquireSRWLockExclusive(&f->lock);
    BOOL ok = !f->open && !f->closing && epoch > f->epoch;
    if (ok) {
        f->epoch = epoch;
        f->open = TRUE;
    }
    ReleaseSRWLockExclusive(&f->lock);
    return ok;
}

/* epoch must travel with the work from its producer, never be sampled at delivery. */
static inline callback_ticket callback_enter(callback_fence* f, uint64_t epoch,
                                             enum callback_source source, uint32_t tag)
{
    callback_ticket ticket = {0, 0, 0};
    AcquireSRWLockExclusive(&f->lock);
    if (f->open && f->epoch == epoch && (unsigned)source < CB_SOURCE_COUNT &&
        f->serial != UINT64_MAX) {
        for (unsigned i = 0; i < CB_CAPACITY; ++i) {
            callback_work* w = &f->work[i];
            if (w->serial) continue;
            w->serial = ++f->serial;
            w->tid = GetCurrentThreadId();
            w->source = source;
            w->tag = tag;
            ++f->active;
            ticket.epoch = epoch;
            ticket.serial = w->serial;
            ticket.slot = i;
            break;
        }
    }
    ReleaseSRWLockExclusive(&f->lock);
    return ticket;
}

static inline BOOL callback_leave(callback_fence* f, callback_ticket ticket)
{
    AcquireSRWLockExclusive(&f->lock);
    BOOL ok = ticket.serial && ticket.epoch == f->epoch && ticket.slot < CB_CAPACITY &&
              f->work[ticket.slot].serial == ticket.serial &&
              f->work[ticket.slot].tid == GetCurrentThreadId();
    if (ok) {
        f->work[ticket.slot].serial = 0;
        if (!--f->active && f->closing) WakeAllConditionVariable(&f->changed);
    }
    ReleaseSRWLockExclusive(&f->lock);
    return ok;
}

static inline BOOL callback_close(callback_fence* f, uint64_t epoch)
{
    AcquireSRWLockExclusive(&f->lock);
    BOOL ok = f->open && epoch == f->epoch;
    if (ok) {
        f->open = FALSE;
        f->closing = TRUE;
    }
    ReleaseSRWLockExclusive(&f->lock);
    return ok;
}

/* A failed drain keeps admission closed and all tickets live for a retry. */
static inline enum callback_result callback_drain(callback_fence* f, uint64_t epoch,
                                                 DWORD budget_ms, callback_report* report)
{
    const ULONGLONG start = GetTickCount64();
    enum callback_result result = CB_INVALID;
    report->error = ERROR_SUCCESS;
    report->count = 0;
    if (budget_ms == INFINITE) return CB_INVALID;
    while (!TryAcquireSRWLockExclusive(&f->lock)) {
        if (GetTickCount64() - start >= budget_ms) {
            report->error = ERROR_BUSY;
            return CB_TIMEOUT;
        }
        Sleep(1);
    }
    if (f->closing && f->epoch == epoch) {
        while (f->active) {
            ULONGLONG elapsed = GetTickCount64() - start;
            if (elapsed >= budget_ms) break;
            if (!SleepConditionVariableSRW(&f->changed, &f->lock,
                                           budget_ms - (DWORD)elapsed, 0)) {
                DWORD error = GetLastError();
                if (error != ERROR_TIMEOUT) report->error = error;
                break;
            }
        }
        if (report->error || f->active) {
            for (unsigned i = 0; i < CB_CAPACITY; ++i)
                if (f->work[i].serial) report->live[report->count++] = f->work[i];
            result = report->error ? CB_WAIT_FAILED : CB_TIMEOUT;
        } else {
            f->closing = FALSE;
            result = CB_DRAINED;
        }
    }
    ReleaseSRWLockExclusive(&f->lock);
    return result;
}
