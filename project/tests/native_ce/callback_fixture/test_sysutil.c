#include "queues.inc"
void cellMsgDialog_tick(void) {}
void np_psnr_pump(void) {}
void ps3_np_eula_tick(void) {}
static HANDLE entered, resume;
static int calls;
static void guest(u32 opd, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h)
{
    ++calls;
    SetEvent(entered);
    WaitForSingleObject(resume, INFINITE);
}
static DWORD WINAPI poll_guest(void* arg)
{
    return cellSysutilCheckCallback();
}
int main(void)
{
    entered = CreateEventW(NULL, TRUE, FALSE, NULL);
    resume = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ps3_guest_caller = guest;
    if (!entered || !resume || cellSysutilRegisterCallback(0, (CellSysutilCallback)(uintptr_t)1, NULL))
        return 1;
    cellSysutilQueueEvent(0, 1, 2);
    if (cellSysutilQueueGuestCallback(2, 0, 0) || cellSysutilQueueGuestCallback(3, 0, 0)) return 2;
    HANDLE poll = CreateThread(NULL, 0, poll_guest, NULL, 0, NULL);
    if (!poll || WaitForSingleObject(entered, 2000) != WAIT_OBJECT_0) return 3;
    if (cellSysutilQueueGuestCallback(4, 0, 0) || !r1_sysutil_close() ||
        r1_sysutil_drain(20) || !s_completion_head || !s_callbacks[0].registered) return 4;
    SetEvent(resume);
    if (!r1_sysutil_drain(2000) || WaitForSingleObject(poll, 2000) != WAIT_OBJECT_0) return 5;
    cellSysutilQueueGuestCallback(5, 0, 0);
    cellSysutilQueueEvent(0, 1, 2);
    cellSysutilCheckCallback();
    CloseHandle(poll); CloseHandle(entered); CloseHandle(resume);
    return calls != 1 || s_completion_head || s_completion_tail ||
           s_callbacks[0].registered || s_event_head != s_event_tail;
}
