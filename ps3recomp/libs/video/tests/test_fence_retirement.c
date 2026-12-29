#include <stdint.h>
#include <stdio.h>
#include "../r1_fence_retirement.h"

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "line %d: %s failed\n", __LINE__, #expr); \
        return 1; \
    } \
} while (0)

static ID3D12Fence fence;
static ID3D12CommandQueue queue;
static const UINT64 target = UINT64_C(0x100000007);
static HRESULT signal_result, arm_result;
static UINT64 completed, after_wake;
static unsigned signals, arms, reads_after_arm;
static HANDLE armed_event;
static BOOL wake;

static HRESULT STDMETHODCALLTYPE signal_fence(ID3D12CommandQueue *q,
                                               ID3D12Fence *f, UINT64 value)
{
    ++signals;
    if (q != &queue || f != &fence || value != target)
        return E_INVALIDARG;
    return signal_result;
}

static UINT64 STDMETHODCALLTYPE get_completed(ID3D12Fence *f)
{
    (void)f;
    if (arms)
        ++reads_after_arm;
    return completed;
}

static HRESULT STDMETHODCALLTYPE arm_fence(ID3D12Fence *f, UINT64 value, HANDLE event)
{
    ++arms;
    armed_event = event;
    if (f != &fence || value != target)
        return E_INVALIDARG;
    if (FAILED(arm_result))
        return arm_result;
    if (wake && arms == 1) {
        completed = after_wake;
        if (!SetEvent(event))
            return HRESULT_FROM_WIN32(GetLastError());
    }
    return S_OK;
}

static HRESULT wait_pending(HANDLE event, BOOL notify, UINT64 next)
{
    completed = target - 1;
    arms = reads_after_arm = 0;
    armed_event = NULL;
    wake = notify;
    after_wake = next;
    return r1_fence_wait(&fence, event, target, 1, notify && next >= target ? 250 : 20);
}

int main(void)
{
    ID3D12FenceVtbl fv = {0};
    ID3D12CommandQueueVtbl qv = {0};
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE no_wait = NULL;
    CHECK(event != NULL);
    fv.GetCompletedValue = get_completed;
    fv.SetEventOnCompletion = arm_fence;
    qv.Signal = signal_fence;
    fence.lpVtbl = &fv;
    queue.lpVtbl = &qv;

    CHECK(FAILED(r1_fence_signal(&queue, &fence, 0)));
    CHECK(FAILED(r1_fence_signal(&queue, &fence, UINT64_MAX)));
    CHECK(signals == 0);
    CHECK(r1_fence_signal(&queue, &fence, target) == S_OK);
    signal_result = E_FAIL;
    CHECK(r1_fence_signal(&queue, &fence, target) == E_FAIL);
    CHECK(signals == 2);

    completed = target + 1;
    CHECK(FAILED(r1_fence_wait(&fence, event, 0, 1, 5)));
    CHECK(FAILED(r1_fence_wait(&fence, event, UINT64_MAX, 1, 5)));
    CHECK(r1_fence_wait(&fence, event, target, 1, 5) == S_OK);
    completed = UINT64_MAX;
    CHECK(r1_fence_wait(&fence, event, target, 1, 5) == DXGI_ERROR_DEVICE_REMOVED);
    CHECK(arms == 0);

    arm_result = E_OUTOFMEMORY;
    CHECK(wait_pending(event, FALSE, 0) == E_OUTOFMEMORY);
    CHECK(arms == 1 && armed_event == event);
    arm_result = S_OK;
    CHECK(FAILED(wait_pending(INVALID_HANDLE_VALUE, FALSE, 0)));
    CHECK(armed_event == INVALID_HANDLE_VALUE);

    /* -1 can denote the current process. Force WAIT_FAILED without SYNCHRONIZE. */
    CHECK(DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(),
                          &no_wait, EVENT_MODIFY_STATE, FALSE, 0));
    CHECK(WaitForSingleObject(no_wait, 0) == WAIT_FAILED);
    CHECK(wait_pending(no_wait, FALSE, 0) == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
    CHECK(armed_event == no_wait);
    CloseHandle(no_wait);

    CHECK(wait_pending(event, FALSE, 0) == HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    CHECK(armed_event == event);
    CHECK(wait_pending(event, TRUE, target - 1) == HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    CHECK(reads_after_arm && WaitForSingleObject(event, 0) == WAIT_TIMEOUT);
    CHECK(wait_pending(event, TRUE, target) == S_OK);
    CHECK(reads_after_arm && WaitForSingleObject(event, 0) == WAIT_TIMEOUT);
    CHECK(wait_pending(event, TRUE, UINT64_MAX) == DXGI_ERROR_DEVICE_REMOVED);
    CHECK(reads_after_arm && WaitForSingleObject(event, 0) == WAIT_TIMEOUT);
    CloseHandle(event);
    return 0;
}
