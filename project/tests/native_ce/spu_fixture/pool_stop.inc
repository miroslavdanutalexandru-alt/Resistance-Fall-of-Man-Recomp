/* Producers retain w across sched_unlock() until sched_wake(). Keep retired
 * nodes until all submitters and all detached threads have returned. */
static spu_pool_worker* r1_retired;
static int r1_pool_closed;

int r1_close_pool(void)
{
    if (!TryAcquireSRWLockExclusive(&s_sched)) return 0;
    if (s_pool_head) {
        sched_unlock();
        return 0;
    }
    r1_pool_closed = 1;
    while (s_pool_idle) {
        spu_pool_worker* w = s_pool_idle;
        s_pool_idle = w->next;
        w->woken = 1;
        ++s_pool_lookers;
        sched_wake(&w->cv);
    }
    sched_unlock();
    return 1;
}

void r1_free_retired_pool(void)
{
    while (r1_retired) {
        spu_pool_worker* w = r1_retired;
        r1_retired = w->next;
        free(w);
    }
}
