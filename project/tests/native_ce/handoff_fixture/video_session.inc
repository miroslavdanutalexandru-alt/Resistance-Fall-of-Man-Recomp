/* Render-owner boundary only. Guest submissions and callbacks must already
 * have stopped. Do not release the host's device, swapchain or mouse binding. */
int r1_ce_video_next_guest(void)
{
    if (!s_active || !s_dev || !s_swap || !s_hwnd || s_window_closed || IsWindowVisible(s_hwnd) ||
        GetWindowThreadProcessId(s_hwnd, NULL) != GetCurrentThreadId()) return -1;
    const HWND window = s_hwnd;
    const VkDevice device = s_dev;
    const VkSwapchainKHR swap = s_swap;
    eng_list_stop();
    rsx_draw_engine_shutdown();
    if (vkDeviceWaitIdle(device) != VK_SUCCESS || !IsWindow(window) ||
        window != s_hwnd || device != s_dev || swap != s_swap) return -1;
    rsx_draw_engine_set_default(1);
    if (rsx_draw_engine_init(s_width, s_height)) return -1;
    eng_list_start();
    eng_list_wait_preload();
    s_active = 1;
    fprintf(stderr, "[r1-session] pid=%lu hwnd=%p device=%p swap=%p\n",
            GetCurrentProcessId(), (void*)window, (void*)device, (void*)swap);
    return 0;
}
