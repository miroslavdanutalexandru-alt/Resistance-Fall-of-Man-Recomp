/* One entry per invocation, not per worker: nested dispatch can own a
 * stack-local context. Unlink only after returning to CE's halt landing pad. */
typedef struct r1_spu_run {
    spu_context* ctx;
    struct r1_spu_run* next;
} r1_spu_run;

static SRWLOCK r1_runs_lock = SRWLOCK_INIT;
static r1_spu_run* r1_runs;
static int r1_stopping;

static int r1_spu_stopping(void)
{
    return __atomic_load_n(&r1_stopping, __ATOMIC_ACQUIRE);
}

static int r1_run_enter(r1_spu_run* run, spu_context* ctx)
{
    AcquireSRWLockExclusive(&r1_runs_lock);
    if (r1_spu_stopping()) {
        ReleaseSRWLockExclusive(&r1_runs_lock);
        return 0;
    }
    run->ctx = ctx;
    run->next = r1_runs;
    r1_runs = run;
    ReleaseSRWLockExclusive(&r1_runs_lock);
    return 1;
}

static void r1_run_leave(r1_spu_run* run)
{
    AcquireSRWLockExclusive(&r1_runs_lock);
    r1_spu_run** p = &r1_runs;
    while (*p != run) p = &(*p)->next;
    *p = run->next;
    ReleaseSRWLockExclusive(&r1_runs_lock);
}

/* A successful return means no dispatch frames, NOT host thread completion.
 * The controller must still join workers before releasing any guest state. */
int r1_spu_stop_runs(DWORD budget)
{
    if (budget == INFINITE) return 0;
    const ULONGLONG start = GetTickCount64();
    __atomic_store_n(&r1_stopping, 1, __ATOMIC_RELEASE);
    for (;;) {
        if (TryAcquireSRWLockExclusive(&r1_runs_lock)) {
            const int empty = !r1_runs;
            for (r1_spu_run* run = r1_runs; run; run = run->next) {
                spu_context* ctx = run->ctx;
#ifdef R1_SPU_ADDRESS_WAKE
                if (spu_precise_wake_on()) {
                    volatile LONG* word = spu_wake_word_of(ctx);
                    InterlockedIncrement(word);
                    WakeByAddressAll((PVOID)word);
                    continue;
                }
#endif
                SRWLOCK* lock = (SRWLOCK*)&ctx->ch_wait_lock;
                if (TryAcquireSRWLockExclusive(lock)) {
                    WakeAllConditionVariable((CONDITION_VARIABLE*)&ctx->ch_wait_cv);
                    ReleaseSRWLockExclusive(lock);
                }
            }
            ReleaseSRWLockExclusive(&r1_runs_lock);
            if (empty) return 1;
        }
        if (GetTickCount64() - start >= budget) return 0;
        Sleep(1);
    }
}
