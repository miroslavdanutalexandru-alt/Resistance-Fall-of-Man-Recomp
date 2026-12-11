/* Resistance port launcher: progress of the shader scan / HD UI pack on the Windows taskbar button
 * (green bar; a moving bar while the total is not known yet), so it shows while the launcher is behind other windows.
 * taskbar::show(hwnd, done, total) from the progress timer, taskbar::clear(hwnd) when the work ends. */
#include <shobjidl.h>
#pragma comment(lib, "ole32.lib")

namespace taskbar {

static ITaskbarList3* s_tb;
static bool s_tried;

static ITaskbarList3* get()
{
    if (!s_tried) {
        s_tried = true;
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);   // S_FALSE / RPC_E_CHANGED_MODE are fine: COM is usable either way
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, IID_ITaskbarList3, (void**)&s_tb))) s_tb = NULL;
        else if (FAILED(s_tb->HrInit())) { s_tb->Release(); s_tb = NULL; }
    }
    return s_tb;
}

static void show(HWND hw, unsigned done, unsigned total)
{
    ITaskbarList3* tb = get();
    if (!tb || !hw) return;
    if (total == 0) { tb->SetProgressState(hw, TBPF_INDETERMINATE); return; }
    tb->SetProgressState(hw, TBPF_NORMAL);
    tb->SetProgressValue(hw, done < total ? done : total, total);
}

static void clear(HWND hw)
{
    if (ITaskbarList3* tb = get()) if (hw) tb->SetProgressState(hw, TBPF_NOPROGRESS);
}

} // namespace taskbar
