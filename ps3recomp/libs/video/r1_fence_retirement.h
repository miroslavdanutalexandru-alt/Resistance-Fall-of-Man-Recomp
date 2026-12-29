#ifndef R1_FENCE_RETIREMENT_H
#define R1_FENCE_RETIREMENT_H

#include <stdint.h>
#include <windows.h>
#include <d3d12.h>

static inline HRESULT r1_fence_signal(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 target)
{
    if (!queue || !fence || !target || target == UINT64_MAX) return E_INVALIDARG;
    return queue->lpVtbl->Signal(queue, fence, target);
}

static inline HRESULT r1_fence_wait(ID3D12Fence* fence, HANDLE event, UINT64 target,
                                    DWORD slice_ms, DWORD budget_ms)
{
    if (!fence || !target || target == UINT64_MAX || !slice_ms) return E_INVALIDARG;
    UINT64 done = fence->lpVtbl->GetCompletedValue(fence);
    if (done == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
    if (done >= target) return S_OK;
    if (!event) return E_HANDLE;
    const ULONGLONG start = GetTickCount64();
    HRESULT hr = fence->lpVtbl->SetEventOnCompletion(fence, target, event);
    if (FAILED(hr)) return hr;
    for (;;) {
        const ULONGLONG elapsed = GetTickCount64() - start;
        if (elapsed >= budget_ms) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        DWORD remaining = budget_ms - (DWORD)elapsed;
        DWORD result = WaitForSingleObject(event, slice_ms < remaining ? slice_ms : remaining);
        if (result == WAIT_FAILED) {
            DWORD error = GetLastError();
            return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
        }
        if (result != WAIT_OBJECT_0 && result != WAIT_TIMEOUT) return E_UNEXPECTED;
        /* A shared auto-reset event may have been signalled for another value. */
        done = fence->lpVtbl->GetCompletedValue(fence);
        if (done == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
        if (done >= target) return S_OK;
    }
}
#endif
