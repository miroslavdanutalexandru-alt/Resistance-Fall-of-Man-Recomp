function(r1_tracked_workload output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../source_hook.cmake")
    set(source "${R1_CE_ROOT}/runtime/spu/spu_workload.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" work)
    set(here "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(next "static spu_async_job* spu_pool_next(spu_pool_worker* w, int just_ran)")
    r1_hook(work "${next}" "#include \"${here}/detached.h\"\n#include \"${here}/pool_stop.inc\"\n${next}")
    set(before "        spu_async_job* before = NULL;\n        spu_async_job* j = spu_pool_startable(NULL, &before);")
    r1_hook(work "${before}" "        if (r1_pool_closed) {
            --s_pool_lookers;
            w->next = r1_retired;
            r1_retired = w;
            sched_unlock();
            return NULL;
        }
${before}")
    set(take "        spu_async_job* j = spu_pool_next(w, ran);")
    r1_hook(work "${take}" "${take}\n        if (!j) break;")
    set(submit "static int spu_task_pool_submit(spu_async_job* j)\n{\n    sched_lock();")
    r1_hook(work "${submit}" "${submit}\n    if (r1_pool_closed) { sched_unlock(); return 0; }")
    foreach(pair IN ITEMS "pool;w" "async;j")
        list(GET pair 0 kind)
        list(GET pair 1 arg)
        set(call "256u << 20, spu_${kind}_thread, ${arg},\n                             STACK_SIZE_PARAM_IS_A_RESERVATION")
        r1_hook(work "HANDLE th = CreateThread(NULL, ${call}, NULL);" "BOOL th = r1_spawn_detached(${call});")
    endforeach()
    r1_hook(work "    CloseHandle(th);   /* detached */" "")
    if(PROJECT_NAME STREQUAL "R1SpuStop")
        string(APPEND work [=[
int r1_test_idle_worker(void)
{
    sched_lock();
    ++s_pool_lookers;
    sched_unlock();
    if (!spu_pool_new_thread()) return 0;
    ULONGLONG start = GetTickCount64();
    do {
        sched_lock();
        int ready = s_pool_idle != NULL;
        sched_unlock();
        if (ready) return 1;
        Sleep(1);
    } while (GetTickCount64() - start < 2000);
    return 0;
}
]=])
    endif()
    set(unit "${CMAKE_CURRENT_BINARY_DIR}/ce_spu/spu_workload.c")
    file(CONFIGURE OUTPUT "${unit}" CONTENT "@work@" @ONLY)
    set(${output} "${unit};${here}/detached.c" PARENT_SCOPE)
endfunction()

function(r1_track_spurs)
    set(here "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(watch "static DWORD WINAPI pm_write_watch(LPVOID unused)")
    r1_hook(spurs "${watch}" "#include \"${here}/detached.h\"\n${watch}")
    r1_hook(spurs "CreateThread(NULL, 1u << 18, pm_write_watch, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);"
        "r1_spawn_detached(1u << 18, pm_write_watch, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION);")
    r1_hook(spurs "HANDLE th = CreateThread(NULL, 1u << 20, jc_worker, (LPVOID)(intptr_t)i, 0, NULL);
            if (th) { CloseHandle(th); n++; }"
        "if (r1_spawn_detached(1u << 20, jc_worker, (LPVOID)(intptr_t)i, 0)) n++;")
    r1_hook(spurs "HANDLE th = CreateThread(NULL, 8u << 20, fn, arg, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (th) CloseHandle(th); else fprintf"
        "if (!r1_spawn_detached(8u << 20, fn, arg, STACK_SIZE_PARAM_IS_A_RESERVATION)) fprintf")
    r1_hook(spurs "HANDLE th = CreateThread(NULL, 1u << 20, jc_thread, (LPVOID)(intptr_t)i, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
            if (th) CloseHandle(th);
            else s_jobchains[i].running = 0;"
        "if (!r1_spawn_detached(1u << 20, jc_thread, (LPVOID)(intptr_t)i, STACK_SIZE_PARAM_IS_A_RESERVATION))
                s_jobchains[i].running = 0;")
    set(loop "        while (s_jcq_head == s_jcq_tail)
            SleepConditionVariableSRW(&s_jcq_work, &s_jcq_lock, INFINITE, 0);")
    r1_hook(spurs "static DWORD WINAPI jc_worker(LPVOID p)\n{"
        "static int r1_jc_closed;
int r1_close_jc_pool(void)
{
    if (!TryAcquireSRWLockExclusive(&s_jcq_lock)) return 0;
    if (s_jcq_head != s_jcq_tail) { ReleaseSRWLockExclusive(&s_jcq_lock); return 0; }
    r1_jc_closed = 1;
    WakeAllConditionVariable(&s_jcq_work);
    WakeAllConditionVariable(&s_jcq_done);
    ReleaseSRWLockExclusive(&s_jcq_lock);
    return 1;
}
static DWORD WINAPI jc_worker(LPVOID p)
{")
    r1_hook(spurs "${loop}" "        while (s_jcq_head == s_jcq_tail && !r1_jc_closed)
            SleepConditionVariableSRW(&s_jcq_work, &s_jcq_lock, INFINITE, 0);
        if (r1_jc_closed) { ReleaseSRWLockExclusive(&s_jcq_lock); return 0; }")
    r1_hook(spurs "    while (s_jobchains[slot].inflight >= (long)par)
        SleepConditionVariableSRW(&s_jcq_done, &s_jcq_lock, INFINITE, 0);"
        "    while (!r1_jc_closed && s_jobchains[slot].inflight >= (long)par)
        SleepConditionVariableSRW(&s_jcq_done, &s_jcq_lock, INFINITE, 0);
    if (r1_jc_closed) { ReleaseSRWLockExclusive(&s_jcq_lock); return 0; }")
    set(spurs "${spurs}" PARENT_SCOPE)
endfunction()
